#include "pure_native_battle_audio.hpp"
#include "../../assets/asset_file.hpp"
#include "../../audio/wave_loader.hpp"
#include <QMediaDevices>
#include <algorithm>
#include <cstring>

namespace mnm::shell {
namespace {

struct CueAssetMapping {
  BattleAudioCue cue;
  const char *primaryPath;
  const char *fallbackPath;
  qint64 cooldownMs;
};

constexpr CueAssetMapping kCueMappings[] = {
    {BattleAudioCue::orderClick, "Sounds/Default click.wav", "Sounds/Spell click.wav", 40},
    {BattleAudioCue::summon, "Sounds/Summon creature.wav", "Sounds/Generic spell cast.wav", 80},
    {BattleAudioCue::cure, "Sounds/Cure.wav", "Sounds/Generic spell cast.wav", 120},
    {BattleAudioCue::bloodLust, "Sounds/Bloodlust.wav", "Sounds/Generic spell cast.wav", 120},
    {BattleAudioCue::magicSphere, "Sounds/Magic sphere.wav", "Sounds/Generic spell cast.wav", 100},
    {BattleAudioCue::castFail, "Sounds/Spell fail 1.wav", "Sounds/Spell fail 2.wav", 120},
    {BattleAudioCue::meleeHit, "Sounds/Magic sword.wav", "Sounds/Bone crunch.wav", 90},
    {BattleAudioCue::creatureDeath, "Sounds/Death.wav", "Sounds/Creature explode.wav", 120},
    {BattleAudioCue::wizardDeath, "Sounds/Ewiz die.wav", "Sounds/Fwiz die.wav", 200},
    {BattleAudioCue::manaPulse, "Sounds/Mana recharge.wav", "Sounds/Mana sprite.wav", 500},
    {BattleAudioCue::victory, "Sounds/Campaniform bell.wav", "Sounds/Mana recharge.wav", 300},
    {BattleAudioCue::defeat, "Sounds/Fwiz die.wav", "Sounds/Death.wav", 300},
    {BattleAudioCue::rangedShot, "Sounds/Ranged combat.wav", "Sounds/Magic bow shoot.wav", 90},
    {BattleAudioCue::fireball, "Sounds/Fireball.wav", "Sounds/Explode 1.wav", 100},
    {BattleAudioCue::lightning, "Sounds/Ball lightning.wav", "Sounds/Thunder 1.wav", 100},
    {BattleAudioCue::meteor, "Sounds/Meteor strike.wav", "Sounds/Explode 2.wav", 140},
    {BattleAudioCue::areaHazard, "Sounds/Fire.wav", "Sounds/Pestilence.wav", 160},
    {BattleAudioCue::totem, "Sounds/Totem of life.wav", "Sounds/Totem.wav", 140},
    {BattleAudioCue::bury, "Sounds/Bury.wav", "Sounds/Rock hit grass.wav", 140},
    {BattleAudioCue::disenchant, "Sounds/Disbelieve.wav", "Sounds/Generic spell cast.wav", 120},
    {BattleAudioCue::teleport, "Sounds/Teleport.wav", "Sounds/Portal open.wav", 120},
    {BattleAudioCue::invisibility, "Sounds/Invisibility.wav", "Sounds/Generic spell cast.wav", 120},
    {BattleAudioCue::gorgonStare, "Sounds/Gorgon stare.wav", "Sounds/Generic spell cast.wav", 120},
    {BattleAudioCue::levitate, "Sounds/Levitate.wav", "Sounds/Magic wings.wav", 120},
    {BattleAudioCue::subversion, "Sounds/Subversion.wav", "Sounds/Lure.wav", 120},
    {BattleAudioCue::buff, "Sounds/Iron skin.wav", "Sounds/Haste.wav", 120},
    {BattleAudioCue::itemPickup, "Sounds/Pick up.wav", "Sounds/Mana sprite.wav", 100},
    {BattleAudioCue::castInterrupt, "Sounds/Spell fail 2.wav", "Sounds/Spell fail 1.wav", 120},
};

qint64 cooldownFor(BattleAudioCue cue) {
  for (const auto &m : kCueMappings)
    if (m.cue == cue)
      return m.cooldownMs;
  return 60;
}

std::optional<mnm::audio::Wave> tryLoadWave(mnm::assets::AssetStore &store,
                                            const char *path) {
  if (!path || !*path)
    return std::nullopt;
  auto opened = store.open(path);
  auto *filePtr = std::get_if<std::unique_ptr<mnm::assets::AssetFile>>(&opened);
  if (!filePtr || !*filePtr)
    return std::nullopt;
  try {
    return mnm::audio::loadWave(**filePtr);
  } catch (const std::exception &) {
    return std::nullopt;
  }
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
  if (status)
    out.result = status->result;
  return out;
}

PureNativeBattleAudio::PureNativeBattleAudio(QObject *parent) : QObject(parent) {
  clock_.start();
}

PureNativeBattleAudio::~PureNativeBattleAudio() { stop(); }

bool PureNativeBattleAudio::start(const std::filesystem::path &assetsRoot,
                                  bool preferSilent) {
  stop();
  error_.clear();

  auto storeResult = mnm::assets::AssetStore::create(assetsRoot);
  if (const auto *err = std::get_if<mnm::assets::Error>(&storeResult)) {
    error_ = QString::fromStdString(err->detail);
    return false;
  }
  auto &store = std::get<mnm::assets::AssetStore>(storeResult);

  QAudioDevice audioDevice;
  std::uint32_t sampleRate = 48000;
  bool useHardware = false;
  if (!preferSilent) {
    audioDevice = QMediaDevices::defaultAudioOutput();
    if (!audioDevice.isNull()) {
      const auto fmt = mnm::audio::selectOutputFormat(audioDevice);
      if (fmt.isValid() && fmt.sampleRate() > 0) {
        sampleRate = std::uint32_t(fmt.sampleRate());
        useHardware = true;
      }
    }
  }

  device_ = std::make_unique<mnm::audio::Device>(32 * 1024 * 1024, 128, sampleRate);
  mnm::audio::BufferId primary = 0;
  device_->createPrimary(0x81u, primary);
  device_->setPrimaryVolume(muted_ ? -10000 : -300);
  device_->playPrimary(1u);

  for (const auto &mapping : kCueMappings) {
    auto wave = tryLoadWave(store, mapping.primaryPath);
    if (!wave)
      wave = tryLoadWave(store, mapping.fallbackPath);
    if (!wave || wave->samples.empty())
      continue;
    mnm::audio::BufferId id = 0;
    if (device_->createStatic(0xeau, wave->format, wave->samples.size(), id) !=
        mnm::audio::Error::ok)
      continue;
    mnm::audio::WriteLock lock;
    if (device_->lock(id, 0, wave->samples.size(), 0, lock) !=
        mnm::audio::Error::ok) {
      device_->release(id);
      continue;
    }
    std::memcpy(lock.first.data, wave->samples.data(), wave->samples.size());
    if (device_->unlock(lock, wave->samples.size(), 0) != mnm::audio::Error::ok) {
      device_->release(id);
      continue;
    }
    cueBuffers_[mapping.cue] = id;
  }

  output_ = std::make_unique<mnm::audio::QtOutput>(*device_, this);
  output_->failed = [this](const QString &message) {
    error_ = message;
    if (output_ && !output_->silent())
      output_->startSilent();
  };
  if (useHardware) {
    if (!output_->start(audioDevice)) {
      error_ = output_->lastError();
      output_->startSilent();
    }
  } else {
    output_->startSilent();
  }
  return running() && !cueBuffers_.empty();
}

void PureNativeBattleAudio::stop() {
  if (output_) {
    output_->failed = {};
    output_->stop();
  }
  output_.reset();
  activeVoices_.clear();
  cueBuffers_.clear();
  lastPlayedMs_.clear();
  device_.reset();
}

void PureNativeBattleAudio::setMuted(bool muted) {
  muted_ = muted;
  if (device_)
    device_->setPrimaryVolume(muted_ ? -10000 : -300);
}

void PureNativeBattleAudio::reapCompletedVoices() {
  if (!device_)
    return;
  auto it = activeVoices_.begin();
  while (it != activeVoices_.end()) {
    const auto voice = device_->voice(*it);
    if (!voice || voice->playback != mnm::audio::Playback::playing) {
      device_->release(*it);
      it = activeVoices_.erase(it);
    } else {
      ++it;
    }
  }
}

bool PureNativeBattleAudio::play(BattleAudioCue cue, std::int32_t volumeAttenuation) {
  if (!device_ || !running())
    return false;
  const auto bufIt = cueBuffers_.find(cue);
  if (bufIt == cueBuffers_.end())
    return false;

  const qint64 now = clock_.elapsed();
  const auto lastIt = lastPlayedMs_.find(cue);
  if (lastIt != lastPlayedMs_.end() && now - lastIt->second < cooldownFor(cue))
    return false;

  reapCompletedVoices();
  while (activeVoices_.size() >= 16) {
    device_->stop(activeVoices_.front());
    device_->release(activeVoices_.front());
    activeVoices_.erase(activeVoices_.begin());
  }

  mnm::audio::BufferId voiceId = 0;
  if (device_->duplicate(bufIt->second, voiceId) != mnm::audio::Error::ok)
    return false;
  device_->setVolume(voiceId, std::clamp(volumeAttenuation, -10000, 0));
  if (device_->play(voiceId, 0) != mnm::audio::Error::ok) {
    device_->release(voiceId);
    return false;
  }
  activeVoices_.push_back(voiceId);
  lastPlayedMs_[cue] = now;
  lastCue_ = cue;
  ++playedCount_;
  return true;
}

void PureNativeBattleAudio::observeTransition(const BattleAudioSnapshot &before,
                                              const BattleAudioSnapshot &after) {
  if (after.result != before.result) {
    if (after.result == mnm::scene::BattleResult::victory) {
      play(BattleAudioCue::wizardDeath, -300);
      play(BattleAudioCue::victory, -200);
      return;
    }
    if (after.result == mnm::scene::BattleResult::defeat) {
      play(BattleAudioCue::defeat, -200);
      return;
    }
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
  if (after.deaths > before.deaths)
    play(BattleAudioCue::creatureDeath, -400);
  if (after.summons > before.summons)
    play(BattleAudioCue::summon, -500);
  if (after.heals > before.heals)
    play(BattleAudioCue::cure, -500);
  if (after.impacts > before.impacts)
    play(BattleAudioCue::magicSphere, -500);
  else if (after.hits > before.hits)
    play(BattleAudioCue::meleeHit, -700);
  if (after.regeneration > before.regeneration)
    play(BattleAudioCue::manaPulse, -1200);
}

} // namespace mnm::shell
