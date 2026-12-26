#include "pure_native_music_host.hpp"
#include <QAudioDevice>
#include <QMediaDevices>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <stdexcept>
#include <vector>

namespace mnm::shell {
namespace {

std::uint16_t attenuationToMusicLevel(int attenuation) {
  if (attenuation <= -4950)
    return 0u;
  if (attenuation >= 0)
    return 65535u;
  // Logarithmic DirectSound millibel-to-linear amplitude curve (matching audio/mixer.cpp
  // and MenuMusicController::gain) so Music and SFX sliders share identical perceptual dB steps.
  const double linear = std::pow(10.0, double(attenuation) / 2000.0);
  return std::uint16_t(std::clamp(std::lround(linear * 65535.0), 0L, 65535L));
}

// Deterministic silent transport advertising standard Magic & Mayhem CD tracks
// (2..13) when prepared CD WAV files are absent or headless testing is active.
class SilentRealmMusicTransport final : public mnm::audio::RealmMusicTransport {
public:
  bool playTrack(std::uint32_t track, bool loop) override {
    if (track < 2 || track > 13)
      return false;
    activeTrack_ = track;
    looping_ = loop;
    paused_ = false;
    return true;
  }
  void stop() override {
    activeTrack_ = 0;
    paused_ = false;
  }
  bool pause() override {
    if (activeTrack_ == 0)
      return false;
    paused_ = true;
    return true;
  }
  bool resume() override {
    if (activeTrack_ == 0)
      return false;
    paused_ = false;
    return true;
  }
  void setVolume(std::uint16_t level) override { volume_ = level; }
  std::vector<std::uint32_t> availableTracks() const override {
    return {2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13};
  }

private:
  std::uint32_t activeTrack_ = 0;
  bool looping_ = false;
  bool paused_ = false;
  std::uint16_t volume_ = 65535;
};

bool isValidMusicCatalogDir(const std::filesystem::path &dir) {
  if (dir.empty())
    return false;
  std::error_code ec;
  const auto dirSt = std::filesystem::symlink_status(dir, ec);
  if (ec || std::filesystem::is_symlink(dirSt) || !std::filesystem::is_directory(dirSt))
    return false;
  const auto manifest = dir / "manifest.json";
  const auto manSt = std::filesystem::symlink_status(manifest, ec);
  return !ec && !std::filesystem::is_symlink(manSt) && std::filesystem::is_regular_file(manSt);
}

std::filesystem::path findPreparedMusicCatalog(const std::filesystem::path &assetsRoot,
                                               const std::filesystem::path &explicitDir) {
  if (isValidMusicCatalogDir(explicitDir))
    return explicitDir;

  // Honor MNM_MUSIC_CATALOG exported by ./run-native.sh --music-dir and packaged bundles.
  if (const char *envDir = std::getenv("MNM_MUSIC_CATALOG"); envDir && envDir[0] != '\0') {
    const std::filesystem::path envPath(envDir);
    if (isValidMusicCatalogDir(envPath))
      return envPath;
  }

  // Check standard repo-relative catalog locations beside assetsRoot (e.g. working/game-clean ->
  // working/assets/native-cd-audio-20261012).
  const auto candidate1 = assetsRoot.parent_path() / "assets" / "native-cd-audio-20261012";
  if (isValidMusicCatalogDir(candidate1))
    return candidate1;
  const auto candidate2 = std::filesystem::path("working/assets/native-cd-audio-20261012");
  if (isValidMusicCatalogDir(candidate2))
    return candidate2;
  return {};
}

} // namespace

PureNativeMusicHost::PureNativeMusicHost(QObject *parent)
    : QObject(parent), fadeTimer_(new QTimer(this)) {
  fadeTimer_->setInterval(40);
  connect(fadeTimer_, &QTimer::timeout, this, [this] {
    if (controller_)
      controller_->advanceFade(40);
  });
}

PureNativeMusicHost::~PureNativeMusicHost() { stop(); }

bool PureNativeMusicHost::start(const std::filesystem::path &assetsRoot,
                                const std::filesystem::path &musicCatalogDir,
                                bool preferSilent) {
  stop();
  error_.clear();

  mnm::audio::MusicConfig config;
  try {
    config = mnm::audio::MusicConfig::load(assetsRoot);
  } catch (const std::exception &e) {
    error_ = QString::fromUtf8(e.what());
    // Fall back to default CFG/music.cfg constants so tests/minimal roots still work.
    config = mnm::audio::MusicConfig{};
  }

  std::unique_ptr<mnm::audio::RealmMusicTransport> transport;
  const auto catalogPath = findPreparedMusicCatalog(assetsRoot, musicCatalogDir);
  if (!catalogPath.empty()) {
    const bool audible = !preferSilent && !QMediaDevices::defaultAudioOutput().isNull();
    auto svc = std::make_unique<mnm::audio::MusicService>(
        mnm::audio::makeQtMusicOutput(audible, /*capturePcm=*/!audible), this);
    if (svc->initialize(catalogPath)) {
      transport = mnm::audio::makeMusicServiceTransport(*svc);
      service_ = std::move(svc);
      catalogPath_ = catalogPath;
      hasPreparedTracks_ = true;
      audible_ = audible;
    }
  }

  if (!transport) {
    transport = std::make_unique<SilentRealmMusicTransport>();
    hasPreparedTracks_ = false;
    audible_ = false;
  }

  controller_ = std::make_unique<mnm::audio::RealmMusicController>(
      std::move(config), std::move(transport), 17u);
  controller_->setMasterVolume(attenuationToMusicLevel(masterVolumeAttenuation_));
  controller_->setDucked(ducked_, duckPermille_);
  controller_->setMuted(muted_);
  fadeTimer_->start();
  return true;
}

void PureNativeMusicHost::stop() {
  if (fadeTimer_)
    fadeTimer_->stop();
  if (controller_) {
    controller_->stop(0);
    controller_.reset();
  }
  if (service_) {
    service_->close();
    service_.reset();
  }
  audible_ = false;
  hasPreparedTracks_ = false;
  catalogPath_.clear();
}

bool PureNativeMusicHost::enterMainMenu(std::uint32_t fadeMs) {
  return controller_ && controller_->enterMainMenu(effectiveFadeMs(fadeMs));
}

bool PureNativeMusicHost::enterRealmMap(std::uint32_t fadeMs) {
  return controller_ && controller_->enterRealmMap(effectiveFadeMs(fadeMs));
}

bool PureNativeMusicHost::enterBattleForLabel(std::string_view realmOrSection,
                                              std::uint32_t fadeMs) {
  if (!controller_)
    return false;
  const std::uint32_t fade = effectiveFadeMs(fadeMs);
  if (const auto colon = realmOrSection.find(':'); colon != std::string_view::npos) {
    if (controller_->enterBattleForLabel(realmOrSection.substr(colon + 1), fade))
      return true;
    return controller_->enterBattleForLabel(realmOrSection.substr(0, colon), fade);
  }
  return controller_->enterBattleForLabel(realmOrSection, fade);
}

bool PureNativeMusicHost::enterVictory(std::uint32_t fadeMs) {
  return controller_ && controller_->enterVictory(effectiveFadeMs(fadeMs));
}

bool PureNativeMusicHost::enterDefeat(std::uint32_t fadeMs) {
  return controller_ && controller_->enterDefeat(effectiveFadeMs(fadeMs));
}

void PureNativeMusicHost::setMuted(bool muted) {
  muted_ = muted;
  if (controller_)
    controller_->setMuted(muted_);
}

void PureNativeMusicHost::setMasterVolumeAttenuation(int attenuation) {
  masterVolumeAttenuation_ = std::clamp(attenuation, -5000, 0);
  if (controller_)
    controller_->setMasterVolume(attenuationToMusicLevel(masterVolumeAttenuation_));
}

void PureNativeMusicHost::setDucked(bool ducked, std::uint16_t duckPermille) {
  ducked_ = ducked;
  duckPermille_ = std::clamp<std::uint16_t>(duckPermille, 0u, 1000u);
  if (controller_)
    controller_->setDucked(ducked_, duckPermille_);
}

bool PureNativeMusicHost::ducked() const {
  return controller_ ? controller_->state().ducked : ducked_;
}

bool PureNativeMusicHost::muted() const {
  return controller_ ? controller_->state().muted : muted_;
}

mnm::audio::RealmMusicState PureNativeMusicHost::state() const {
  return controller_ ? controller_->state() : mnm::audio::RealmMusicState{};
}

QString PureNativeMusicHost::statusSummary() const {
  if (!controller_)
    return QStringLiteral("Music Off");
  const auto s = controller_->state();
  if (s.muted)
    return QStringLiteral("Music Muted");
  const char *realm = mnm::audio::musicRealmName(s.realm);
  switch (s.context) {
  case mnm::audio::MusicContext::mainMenu:
    return QStringLiteral("Menu Track %1").arg(s.currentTrack);
  case mnm::audio::MusicContext::realmMap:
    return QStringLiteral("Realm Map Track %1").arg(s.currentTrack);
  case mnm::audio::MusicContext::battle:
    return QStringLiteral("%1 Track %2").arg(QLatin1String(realm)).arg(s.currentTrack);
  case mnm::audio::MusicContext::victory:
    return QStringLiteral("Victory Track %1").arg(s.currentTrack);
  case mnm::audio::MusicContext::defeat:
    return QStringLiteral("Defeat Track %1").arg(s.currentTrack);
  case mnm::audio::MusicContext::stopped:
  default:
    return QStringLiteral("Music Stopped");
  }
}

} // namespace mnm::shell
