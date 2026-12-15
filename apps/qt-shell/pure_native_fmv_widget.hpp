#pragma once

#include "native_playback.hpp"
#include <QImage>
#include <QString>
#include <QStringList>
#include <QWidget>
#include <cstdint>
#include <filesystem>
#include <memory>

namespace mnm::shell {

// Pure-native FMV cutscene presentation widget backed by NativePlayback.
// Plays installed FMV/*.avi clips (Intro0, Intro1, Celtic, Greek, Medieval)
// with aspect-preserving frame presentation and keyboard/mouse skip handling.
class PureNativeFmvWidget final : public QWidget {
  Q_OBJECT

public:
  explicit PureNativeFmvWidget(QWidget *parent = nullptr);
  ~PureNativeFmvWidget() override;

  // Resolves an installed FMV path (e.g. "FMV/Celtic.avi") case-insensitively.
  static QString resolveInstalledFmvPath(const std::filesystem::path &assetsRoot,
                                         const QString &relativePath);

  // Starts playing a sequence of relative FMV paths under assetsRoot.
  // Returns false if none of the requested clips exist on disk.
  bool startSequence(const std::filesystem::path &assetsRoot,
                     const QStringList &relativePaths,
                     bool audible,
                     float volume = 1.0f);

  void skipCurrent();
  void skipAll();
  void stop();
  void setVolume(float volume);

  bool isPlaying() const { return active_; }
  const QString &currentClip() const { return currentClip_; }
  std::uint32_t framesPresented() const { return framesPresented_; }
  int remainingClips() const { return int(queue_.size()); }

signals:
  void clipStarted(const QString &clipPath);
  void sequenceFinished(bool skipped);

protected:
  void paintEvent(QPaintEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;

private:
  void advanceQueue();
  void completeSequence(bool skipped);

  QStringList queue_;
  QString currentClip_;
  QImage currentFrame_;
  std::unique_ptr<NativePlayback> playback_;
  bool active_ = false;
  bool audible_ = true;
  float volume_ = 1.0f;
  std::uint32_t framesPresented_ = 0;
};

} // namespace mnm::shell
