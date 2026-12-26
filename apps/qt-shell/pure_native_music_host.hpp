#pragma once

#include "../../audio/music_service.hpp"
#include "../../audio/realm_music_controller.hpp"
#include <QObject>
#include <QString>
#include <QTimer>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string_view>

namespace mnm::shell {

// Qt-threaded music host bridging CFG/music.cfg + RealmMusicController onto
// either a prepared CD MusicService catalog or a deterministic silent transport
// when no CD audio tracks are staged or silent mode is requested.
class PureNativeMusicHost final : public QObject {
public:
  explicit PureNativeMusicHost(QObject *parent = nullptr);
  ~PureNativeMusicHost() override;

  bool start(const std::filesystem::path &assetsRoot,
             const std::filesystem::path &musicCatalogDir = {},
             bool preferSilent = false);
  void stop();

  bool enterMainMenu(std::uint32_t fadeMs = 200);
  bool enterRealmMap(std::uint32_t fadeMs = 200);
  bool enterBattleForLabel(std::string_view realmOrSection, std::uint32_t fadeMs = 200);
  bool enterVictory(std::uint32_t fadeMs = 120);
  bool enterDefeat(std::uint32_t fadeMs = 120);

  void setMuted(bool muted);
  bool muted() const;
  void setMasterVolumeAttenuation(int attenuation);
  int masterVolumeAttenuation() const { return masterVolumeAttenuation_; }
  void setDucked(bool ducked, std::uint16_t duckPermille = 400);
  bool ducked() const;
  bool active() const { return bool(controller_); }
  bool audible() const { return audible_; }
  bool hasPreparedTracks() const { return hasPreparedTracks_; }
  const std::filesystem::path &catalogPath() const { return catalogPath_; }
  mnm::audio::RealmMusicState state() const;
  QString statusSummary() const;
  QString lastError() const { return error_; }

private:
  std::uint32_t effectiveFadeMs(std::uint32_t fadeMs) const {
    return (audible_ && hasPreparedTracks_) ? fadeMs : 0u;
  }

  std::unique_ptr<mnm::audio::MusicService> service_;
  std::unique_ptr<mnm::audio::RealmMusicController> controller_;
  QTimer *fadeTimer_ = nullptr;
  bool audible_ = false;
  bool hasPreparedTracks_ = false;
  bool muted_ = false;
  bool ducked_ = false;
  std::uint16_t duckPermille_ = 400;
  int masterVolumeAttenuation_ = -1500;
  std::filesystem::path catalogPath_;
  QString error_;
};

} // namespace mnm::shell
