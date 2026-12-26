#include "pure_native_battle_audio.hpp"
#include "pure_native_battle_audio_internal.hpp"
#include "../../assets/asset_file.hpp"
#include <QMediaDevices>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace mnm::shell {
namespace {

using namespace battle_audio_detail;

} // namespace

PureNativeBattleAudio::PureNativeBattleAudio(QObject *parent) : QObject(parent) {
  clock_.start();
}

PureNativeBattleAudio::~PureNativeBattleAudio() { stop(); }

std::uint64_t PureNativeBattleAudio::nowMs() const {
  if (headlessOffline_)
    return testClockOffsetMs_;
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
        mnm::audio::SystemSoundCue::countdownTick,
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
  hasLastFootfallTick_ = false;
  lastFootfallTick_ = 0;
  lastSpeciesFootfallTick_.clear();
  hasLastIdleBarkTick_ = false;
  lastIdleBarkTick_ = 0;
  idleBarkCursor_ = 0;
  return true;
}

bool PureNativeBattleAudio::startHeadlessOffline(const std::filesystem::path &assetsRoot,
                                                 std::uint32_t outputRate) {
  stop();
  error_.clear();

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
    player_->setMasterVolume(masterVolume_);
    for (std::size_t i = 0; i < 4; ++i) {
      const auto ch = static_cast<mnm::audio::AudioChannel>(i);
      const std::int32_t effective =
          (channelVolumes_[i] <= kChannelSilenceFloor) ? -10000 : channelVolumes_[i];
      player_->setChannelVolume(ch, effective);
      player_->setChannelMuted(ch, channelMuted_[i]);
    }
    player_->setListener(listener_);
  } catch (const std::exception &e) {
    error_ = QString::fromUtf8(e.what());
    player_.reset();
    return false;
  }

  headlessOffline_ = true;
  hasLastFootfall_ = false;
  lastFootfallMs_ = 0;
  lastSpeciesFootfallMs_.clear();
  lastIdleBarkMs_ = nowMs();
  hasLastFootfallTick_ = false;
  lastFootfallTick_ = 0;
  lastSpeciesFootfallTick_.clear();
  hasLastIdleBarkTick_ = false;
  lastIdleBarkTick_ = 0;
  idleBarkCursor_ = 0;
  return true;
}

void PureNativeBattleAudio::stop() {
  headlessOffline_ = false;
  managedLoops_.clear();
  waterAmbientLoop_ = 0;
  natureAmbientLoop_ = 0;
  portalAmbientLoop_ = 0;
  countdownAlarmLoop_ = 0;
  countdownAlarmActive_ = false;
  ambientWaterVolume_ = -10000;
  ambientNatureVolume_ = -10000;
  ambientPortalVolume_ = -10000;
  hasLastFootfall_ = false;
  lastFootfallMs_ = 0;
  lastSpeciesFootfallMs_.clear();
  lastIdleBarkMs_ = 0;
  hasLastFootfallTick_ = false;
  lastFootfallTick_ = 0;
  lastSpeciesFootfallTick_.clear();
  hasLastIdleBarkTick_ = false;
  lastIdleBarkTick_ = 0;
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

bool PureNativeBattleAudio::playSpecialOrderAt(std::uint32_t speciesId,
                                               std::int32_t creatureOwner,
                                               std::int32_t localPlayerOwner,
                                               const mnm::audio::SpatialEmitter2D &emitter,
                                               std::uint64_t cooldownMs) {
  if (!player_ || !running() || muted_)
    return false;
  const bool ok = player_->playSpecialOrderAt(speciesId, creatureOwner, localPlayerOwner, emitter,
                                              nowMs(), cooldownMs);
  if (ok) {
    lastCue_ = BattleAudioCue::orderClick;
    const std::int32_t sid =
        player_->catalog().specialOrderSoundId(speciesId, creatureOwner, localPlayerOwner).value_or(0);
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
                                            std::uint64_t cooldownMs,
                                            mnm::audio::AudioChannel channel) {
  if (!player_ || !running() || muted_)
    return false;
  const bool ok = player_->playPe32SoundId(soundId, nowMs(), volumeAttenuation, 0, cooldownMs,
                                           channel);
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
  // Prioritize emitters closest to listener_ so under heavy hazard/totem storms
  // nearby on-screen loops always acquire audible loop slots before distant ones.
  std::vector<std::pair<std::uint64_t, BattleAudioSnapshot::ActiveLoopEmitter>> ordered;
  ordered.reserve(active.size());
  for (const auto &kv : active)
    ordered.push_back(kv);
  auto emitterDistSq = [&](const BattleAudioSnapshot::ActiveLoopEmitter &e) -> float {
    const float dx = e.x - listener_.x;
    const float dy = e.y - listener_.y;
    const float d2 = dx * dx + dy * dy;
    return std::isfinite(d2) ? d2 : 1e30f;
  };
  std::sort(ordered.begin(), ordered.end(),
            [&](const auto &a, const auto &b) {
              const float da = emitterDistSq(a.second);
              const float db = emitterDistSq(b.second);
              return da != db ? (da < db) : (a.first < b.first);
            });
  for (const auto &[composite, e] : ordered) {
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
      if (handle != 0) {
        managedLoops_.emplace(composite, handle);
        // Record authentic Chaos.exe World::UpdateAmbientEffectSounds loops
        // (0x004ff60d: 752 'Generic blob' for Gooey Blob 33; 0x004ff3cd: 721 'Fire' for Fire 58).
        const bool visible =
            !e.inDarkness && (!e.fowVisibility.has_value() || *e.fowVisibility >= 0);
        if (visible && (e.spellId == 33u || e.spellId == 58u)) {
          if (const auto loopSid =
                  player_->catalog().spellSoundId(e.spellId, mnm::audio::SpellSoundPhase::loop)) {
            recordPlayedEvent(*loopSid, e.spellId, -1, -1);
          }
        }
      }
    }
  }
}

void PureNativeBattleAudio::clearLoops() {
  managedLoops_.clear();
  waterAmbientLoop_ = 0;
  natureAmbientLoop_ = 0;
  portalAmbientLoop_ = 0;
  countdownAlarmLoop_ = 0;
  countdownAlarmActive_ = false;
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

void PureNativeBattleAudio::setCountdownAlarmActive(bool active) {
  if (!player_ || !running()) {
    countdownAlarmLoop_ = 0;
    countdownAlarmActive_ = false;
    return;
  }
  if (active) {
    if (countdownAlarmActive_ && countdownAlarmLoop_ != 0 &&
        player_->isLoopActive(countdownAlarmLoop_)) {
      return;
    }
    const std::int32_t soundId =
        player_->catalog().systemCueSoundId(mnm::audio::SystemSoundCue::countdownTick);
    if (soundId <= 0)
      return;
    countdownAlarmLoop_ =
        player_->startLoopSoundId(soundId, std::nullopt, mnm::audio::AudioChannel::ui, 0, 0);
    if (countdownAlarmLoop_ != 0) {
      countdownAlarmActive_ = true;
      recordPlayedEvent(soundId, 0u, -1, -1);
    }
  } else {
    if (countdownAlarmLoop_ != 0) {
      player_->stopLoop(countdownAlarmLoop_);
      countdownAlarmLoop_ = 0;
    }
    countdownAlarmActive_ = false;
  }
}

bool PureNativeBattleAudio::countdownAlarmActive() const {
  return countdownAlarmActive_ && player_ && countdownAlarmLoop_ != 0 &&
         player_->isLoopActive(countdownAlarmLoop_);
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
  case BattleAudioCue::portalEnter:
    catalogSid = kSoundPortalEnterId;
    ok = player_->playSoundId(kSoundPortalEnterId, now, volumeAttenuation, 0, 120,
                              mnm::audio::AudioChannel::spells);
    break;
  case BattleAudioCue::portalVanish:
    catalogSid = kSoundPortalVanishId;
    ok = player_->playSoundId(kSoundPortalVanishId, now, volumeAttenuation, 0, 120,
                              mnm::audio::AudioChannel::spells);
    break;
  case BattleAudioCue::portalClose:
    catalogSid = kSoundPortalCloseId;
    ok = player_->playSoundId(kSoundPortalCloseId, now, volumeAttenuation, 0, 120,
                              mnm::audio::AudioChannel::spells);
    break;
  }
  if (ok) {
    lastCue_ = cue;
    recordPlayedEvent(catalogSid, playedSpellId, -1, -1);
  }
  return ok;
}

} // namespace mnm::shell
