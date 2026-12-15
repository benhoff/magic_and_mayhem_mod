#include "pure_native_fmv_widget.hpp"
#include "../../assets/path_resolver.hpp"
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <algorithm>

namespace mnm::shell {

PureNativeFmvWidget::PureNativeFmvWidget(QWidget *parent) : QWidget(parent) {
  setObjectName(QStringLiteral("pureNativeFmvWidget"));
  setFocusPolicy(Qt::StrongFocus);
  setMinimumSize(320, 240);
  setAutoFillBackground(false);
}

PureNativeFmvWidget::~PureNativeFmvWidget() {
  stop();
}

QString PureNativeFmvWidget::resolveInstalledFmvPath(const std::filesystem::path &assetsRoot,
                                                     const QString &relativePath) {
  if (assetsRoot.empty() || relativePath.trimmed().isEmpty())
    return {};
  auto resolver = assets::PathResolver::create(assetsRoot);
  if (auto *ok = std::get_if<assets::PathResolver>(&resolver)) {
    auto resolved = ok->resolve(relativePath.toStdString());
    if (auto *asset = std::get_if<assets::ResolvedAsset>(&resolved))
      return QString::fromStdString(asset->matchedPath.string());
  }
  const auto direct = assetsRoot / relativePath.toStdString();
  std::error_code ec;
  if (std::filesystem::is_regular_file(direct, ec))
    return QString::fromStdString(direct.string());
  return {};
}

bool PureNativeFmvWidget::startSequence(const std::filesystem::path &assetsRoot,
                                        const QStringList &relativePaths,
                                        bool audible,
                                        float volume) {
  stop();
  QStringList resolved;
  for (const auto &rel : relativePaths) {
    const QString path = resolveInstalledFmvPath(assetsRoot, rel);
    if (!path.isEmpty())
      resolved.push_back(path);
  }
  if (resolved.isEmpty())
    return false;

  queue_ = std::move(resolved);
  audible_ = audible;
  volume_ = std::clamp(volume, 0.0f, 1.0f);
  framesPresented_ = 0;
  active_ = true;
  advanceQueue();
  return active_;
}

void PureNativeFmvWidget::advanceQueue() {
  if (!active_)
    return;
  if (queue_.isEmpty()) {
    completeSequence(false);
    return;
  }

  currentClip_ = queue_.takeFirst();
  currentFrame_ = {};
  playback_ = std::make_unique<NativePlayback>(
      /*movie=*/true, audible_, makePlaybackAudioDevices(), /*allowInitialSilence=*/true);
  playback_->setVolume(volume_);

  QPointer<PureNativeFmvWidget> guard(this);
  playback_->frame = [guard](QImage frame) {
    if (!guard || !guard->active_)
      return;
    guard->currentFrame_ = std::move(frame);
    ++guard->framesPresented_;
    guard->update();
  };
  playback_->finished = [guard](unsigned status) {
    if (!guard || !guard->active_)
      return;
    if (status == MNM_MEDIA_V1_STATUS_CANCELLED)
      return;
    guard->advanceQueue();
  };

  emit clipStarted(currentClip_);
  playback_->start(currentClip_, /*loop=*/false, /*presentVideo=*/true);
  update();
}

void PureNativeFmvWidget::skipCurrent() {
  if (!active_)
    return;
  if (playback_) {
    playback_->finished = {};
    playback_->frame = {};
    playback_->stop(MNM_MEDIA_V1_STATUS_CANCELLED);
    playback_.reset();
  }
  if (queue_.isEmpty()) {
    completeSequence(true);
  } else {
    advanceQueue();
  }
}

void PureNativeFmvWidget::skipAll() {
  if (!active_)
    return;
  queue_.clear();
  if (playback_) {
    playback_->finished = {};
    playback_->frame = {};
    playback_->stop(MNM_MEDIA_V1_STATUS_CANCELLED);
    playback_.reset();
  }
  completeSequence(true);
}

void PureNativeFmvWidget::stop() {
  active_ = false;
  queue_.clear();
  currentClip_.clear();
  currentFrame_ = {};
  if (playback_) {
    playback_->finished = {};
    playback_->frame = {};
    playback_->stop(MNM_MEDIA_V1_STATUS_CANCELLED);
    playback_.reset();
  }
}

void PureNativeFmvWidget::setVolume(float volume) {
  volume_ = std::clamp(volume, 0.0f, 1.0f);
  if (playback_)
    playback_->setVolume(volume_);
}

void PureNativeFmvWidget::completeSequence(bool skipped) {
  if (!active_)
    return;
  active_ = false;
  queue_.clear();
  currentClip_.clear();
  currentFrame_ = {};
  if (playback_) {
    playback_->finished = {};
    playback_->frame = {};
    playback_->stop(MNM_MEDIA_V1_STATUS_CANCELLED);
    playback_.reset();
  }
  update();
  emit sequenceFinished(skipped);
}

void PureNativeFmvWidget::paintEvent(QPaintEvent *) {
  QPainter painter(this);
  painter.fillRect(rect(), Qt::black);

  if (!currentFrame_.isNull()) {
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    const QSize targetSize = currentFrame_.size().scaled(size(), Qt::KeepAspectRatio);
    const QRect targetRect((width() - targetSize.width()) / 2,
                           (height() - targetSize.height()) / 2,
                           targetSize.width(), targetSize.height());
    painter.drawImage(targetRect, currentFrame_);
  }

  painter.setPen(QColor(220, 210, 185, 210));
  const QRect hintRect(0, height() - 32, width(), 24);
  painter.drawText(hintRect, Qt::AlignCenter,
                   QStringLiteral("Press Space, Escape, or Click to skip cutscene"));
}

void PureNativeFmvWidget::keyPressEvent(QKeyEvent *event) {
  if (!active_) {
    QWidget::keyPressEvent(event);
    return;
  }
  if (event->isAutoRepeat()) {
    event->accept();
    return;
  }
  if (event->key() == Qt::Key_Escape) {
    event->accept();
    skipAll();
    return;
  }
  if (event->key() == Qt::Key_Space || event->key() == Qt::Key_Return ||
      event->key() == Qt::Key_Enter) {
    event->accept();
    skipCurrent();
    return;
  }
  QWidget::keyPressEvent(event);
}

void PureNativeFmvWidget::mousePressEvent(QMouseEvent *event) {
  if (active_) {
    event->accept();
    skipCurrent();
    return;
  }
  QWidget::mousePressEvent(event);
}

} // namespace mnm::shell
