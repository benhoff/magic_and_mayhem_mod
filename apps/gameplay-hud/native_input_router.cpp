#include "native_input_router.hpp"
#include <QAbstractSpinBox>
#include <QApplication>
#include <QComboBox>
#include <QEvent>
#include <QGuiApplication>
#include <QImage>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QRubberBand>
#include <QTextEdit>
#include <QWidget>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <unordered_map>

namespace mnm::hud {
namespace {

std::uint16_t readLe16(const std::uint8_t *p) {
  return std::uint16_t(p[0]) | (std::uint16_t(p[1]) << 8);
}

std::uint32_t readLe32(const std::uint8_t *p) {
  return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) |
         (std::uint32_t(p[3]) << 24);
}

int panChordKey(int key, Qt::KeyboardModifiers mods) {
  return key | int(mods & Qt::ShiftModifier);
}

} // namespace

NativeCursorSet::NativeCursorSet() {
  cursors_.insert(int(CursorKind::normal), QCursor(Qt::ArrowCursor));
  cursors_.insert(int(CursorKind::select), QCursor(Qt::PointingHandCursor));
  cursors_.insert(int(CursorKind::move), QCursor(Qt::OpenHandCursor));
  cursors_.insert(int(CursorKind::attack), QCursor(Qt::CrossCursor));
  cursors_.insert(int(CursorKind::cast), QCursor(Qt::CrossCursor));
  cursors_.insert(int(CursorKind::invalidTarget), QCursor(Qt::ForbiddenCursor));
  cursors_.insert(int(CursorKind::noMana), QCursor(Qt::ForbiddenCursor));
  cursors_.insert(int(CursorKind::guard), QCursor(Qt::PointingHandCursor));
  cursors_.insert(int(CursorKind::patrol), QCursor(Qt::CrossCursor));
  cursors_.insert(int(CursorKind::dragBox), QCursor(Qt::SizeAllCursor));
  cursors_.insert(int(CursorKind::scrollLeft), QCursor(Qt::SizeHorCursor));
  cursors_.insert(int(CursorKind::scrollRight), QCursor(Qt::SizeHorCursor));
  cursors_.insert(int(CursorKind::scrollUp), QCursor(Qt::SizeVerCursor));
  cursors_.insert(int(CursorKind::scrollDown), QCursor(Qt::SizeVerCursor));
  cursors_.insert(int(CursorKind::scrollUpLeft), QCursor(Qt::SizeFDiagCursor));
  cursors_.insert(int(CursorKind::scrollUpRight), QCursor(Qt::SizeBDiagCursor));
  cursors_.insert(int(CursorKind::scrollDownLeft), QCursor(Qt::SizeBDiagCursor));
  cursors_.insert(int(CursorKind::scrollDownRight), QCursor(Qt::SizeFDiagCursor));
  cursors_.insert(int(CursorKind::noFire), QCursor(Qt::ForbiddenCursor));
  cursors_.insert(int(CursorKind::pickupObject), QCursor(Qt::OpenHandCursor));
  cursors_.insert(int(CursorKind::openChest), QCursor(Qt::PointingHandCursor));
  cursors_.insert(int(CursorKind::hidden), QCursor(Qt::BlankCursor));
}

std::optional<QCursor> NativeCursorSet::decodeCurBytes(const std::vector<std::uint8_t> &bytes) {
  // Windows CUR format: 6-byte ICONDIR + 16-byte ICONDIRENTRY + DIB (40-byte BITMAPINFOHEADER).
  if (bytes.size() < 22 || bytes.size() > 256 * 1024)
    return std::nullopt;
  const std::uint16_t reserved = readLe16(bytes.data());
  const std::uint16_t type = readLe16(bytes.data() + 2);
  const std::uint16_t count = readLe16(bytes.data() + 4);
  if (reserved != 0 || (type != 2 && type != 1) || count == 0)
    return std::nullopt;

  const std::uint8_t *entry = bytes.data() + 6;
  const int entryWidth = entry[0] == 0 ? 256 : int(entry[0]);
  const int entryHeight = entry[1] == 0 ? 256 : int(entry[1]);
  const int hotX = type == 2 ? int(readLe16(entry + 4)) : 0;
  const int hotY = type == 2 ? int(readLe16(entry + 6)) : 0;
  const std::uint32_t imgSize = readLe32(entry + 8);
  const std::uint32_t imgOffset = readLe32(entry + 12);
  if (imgSize < 40 || imgOffset > bytes.size() || imgSize > bytes.size() - imgOffset)
    return std::nullopt;

  const std::uint8_t *dib = bytes.data() + imgOffset;
  const std::uint32_t hdrSize = readLe32(dib);
  if (hdrSize < 40 || hdrSize > imgSize)
    return std::nullopt;

  const std::int32_t dibW = static_cast<std::int32_t>(readLe32(dib + 4));
  const std::int32_t dibH = static_cast<std::int32_t>(readLe32(dib + 8));
  const std::uint16_t planes = readLe16(dib + 12);
  const std::uint16_t bpp = readLe16(dib + 14);
  const std::uint32_t compression = readLe32(dib + 16);
  const std::uint32_t clrUsed = readLe32(dib + 32);

  const int width = dibW > 0 ? dibW : entryWidth;
  const int height = dibH > 0 ? (dibH / 2 > 0 ? dibH / 2 : dibH) : entryHeight;
  if (planes != 1 || compression != 0 || width <= 0 || width > 128 || height <= 0 || height > 128)
    return std::nullopt;
  if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 24 && bpp != 32)
    return std::nullopt;

  const std::uint32_t paletteEntries =
      bpp <= 8 ? (clrUsed != 0 ? clrUsed : (1u << bpp)) : 0u;
  if (paletteEntries > 256)
    return std::nullopt;

  const std::size_t xorOffset = hdrSize + std::size_t(paletteEntries) * 4u;
  const std::size_t xorStride = ((std::size_t(width) * bpp + 31u) / 32u) * 4u;
  const std::size_t andStride = ((std::size_t(width) + 31u) / 32u) * 4u;
  const std::size_t andOffset = xorOffset + xorStride * std::size_t(height);
  if (xorOffset > imgSize || xorStride * std::size_t(height) > imgSize - xorOffset)
    return std::nullopt;
  const bool hasAndMask = andOffset + andStride * std::size_t(height) <= imgSize;

  const std::uint8_t *palette = dib + hdrSize;
  const std::uint8_t *xorData = dib + xorOffset;
  const std::uint8_t *andData = hasAndMask ? (dib + andOffset) : nullptr;

  QImage image(width, height, QImage::Format_ARGB32);
  image.fill(Qt::transparent);

  for (int row = 0; row < height; ++row) {
    const int srcRow = height - 1 - row; // Bottom-up DIB
    const std::uint8_t *xorRow = xorData + std::size_t(srcRow) * xorStride;
    const std::uint8_t *andRow = andData ? (andData + std::size_t(srcRow) * andStride) : nullptr;
    auto *dst = reinterpret_cast<QRgb *>(image.scanLine(row));
    for (int col = 0; col < width; ++col) {
      const bool masked =
          andRow ? ((andRow[col / 8] >> (7 - (col % 8))) & 1u) != 0u : false;
      if (bpp == 32) {
        const std::uint8_t b = xorRow[col * 4 + 0];
        const std::uint8_t g = xorRow[col * 4 + 1];
        const std::uint8_t r = xorRow[col * 4 + 2];
        const std::uint8_t a = xorRow[col * 4 + 3];
        dst[col] = (a == 0 && masked) ? qRgba(0, 0, 0, 0) : qRgba(r, g, b, a ? a : (masked ? 0 : 255));
      } else if (bpp == 24) {
        const std::uint8_t b = xorRow[col * 3 + 0];
        const std::uint8_t g = xorRow[col * 3 + 1];
        const std::uint8_t r = xorRow[col * 3 + 2];
        dst[col] = masked ? qRgba(0, 0, 0, 0) : qRgba(r, g, b, 255);
      } else {
        std::uint32_t index = 0;
        if (bpp == 8)
          index = xorRow[col];
        else if (bpp == 4)
          index = (col & 1) ? (xorRow[col / 2] & 0x0fu) : ((xorRow[col / 2] >> 4) & 0x0fu);
        else
          index = (xorRow[col / 8] >> (7 - (col % 8))) & 1u;
        if (masked || index >= paletteEntries) {
          dst[col] = qRgba(0, 0, 0, 0);
        } else {
          const std::uint8_t b = palette[index * 4 + 0];
          const std::uint8_t g = palette[index * 4 + 1];
          const std::uint8_t r = palette[index * 4 + 2];
          dst[col] = qRgba(r, g, b, 255);
        }
      }
    }
  }

  const int clampedX = std::clamp(hotX, 0, width - 1);
  const int clampedY = std::clamp(hotY, 0, height - 1);
  return QCursor(QPixmap::fromImage(image), clampedX, clampedY);
}

int NativeCursorSet::loadFromDirectory(const std::filesystem::path &directory) {
  static constexpr std::pair<CursorKind, const char *> kMappings[] = {
      {CursorKind::normal, "default.cur"},
      {CursorKind::select, "select.cur"},
      {CursorKind::move, "move.cur"},
      {CursorKind::attack, "attack.cur"},
      {CursorKind::cast, "spell.cur"},
      {CursorKind::invalidTarget, "invtarget.cur"},
      {CursorKind::noMana, "nomana.cur"},
      {CursorKind::guard, "hover.cur"},
      {CursorKind::patrol, "move.cur"},
      {CursorKind::dragBox, "drag.cur"},
      {CursorKind::scrollLeft, "scrollleft.cur"},
      {CursorKind::scrollRight, "scrollright.cur"},
      {CursorKind::scrollUp, "scrollup.cur"},
      {CursorKind::scrollDown, "scrolldown.cur"},
      {CursorKind::scrollUpLeft, "scrollUpLeft.cur"},
      {CursorKind::scrollUpRight, "scrollupright.cur"},
      {CursorKind::scrollDownLeft, "scrolldwnleft.cur"},
      {CursorKind::scrollDownRight, "scrolldwnright.cur"},
      {CursorKind::noFire, "nofire.cur"},
      {CursorKind::pickupObject, "object.cur"},
      {CursorKind::openChest, "chest.cur"},
  };
  std::unordered_map<std::string, std::filesystem::path> lowerEntries;
  std::error_code dirEc;
  if (std::filesystem::is_directory(directory, dirEc)) {
    for (const auto &de : std::filesystem::directory_iterator(directory, dirEc)) {
      std::error_code fEc;
      if (!de.is_regular_file(fEc))
        continue;
      std::string name = de.path().filename().string();
      std::transform(name.begin(), name.end(), name.begin(),
                     [](unsigned char c) { return char(std::tolower(c)); });
      lowerEntries.emplace(std::move(name), de.path());
    }
  }
  int loaded = 0;
  for (const auto &[kind, filename] : kMappings) {
    auto path = directory / filename;
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input && !lowerEntries.empty()) {
      std::string lower(filename);
      std::transform(lower.begin(), lower.end(), lower.begin(),
                     [](unsigned char c) { return char(std::tolower(c)); });
      if (const auto it = lowerEntries.find(lower); it != lowerEntries.end()) {
        path = it->second;
        input.open(path, std::ios::binary | std::ios::ate);
      }
    }
    if (!input)
      continue;
    const auto size = input.tellg();
    if (size <= 0 || size > 256 * 1024)
      continue;
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    input.seekg(0);
    if (!input.read(reinterpret_cast<char *>(bytes.data()), size))
      continue;
    if (const auto cursor = decodeCurBytes(bytes)) {
      cursors_.insert(int(kind), *cursor);
      loadedAssets_.insert(int(kind));
      ++loaded;
    }
  }
  return loaded;
}

void NativeCursorSet::setAnimatedCursor(CursorKind kind, std::vector<QCursor> frames,
                                        int delayTicks) {
  if (frames.empty())
    return;
  cursors_.insert(int(kind), frames.front());
  loadedAssets_.insert(int(kind));
  if (frames.size() > 1u) {
    animatedCursors_.insert(int(kind), AnimatedEntry{std::move(frames), std::max(0, delayTicks)});
  } else {
    animatedCursors_.remove(int(kind));
  }
}

QCursor NativeCursorSet::cursorFor(CursorKind kind, std::size_t frameIndex) const {
  if (const auto it = animatedCursors_.constFind(int(kind));
      it != animatedCursors_.cend() && !it->frames.empty()) {
    return it->frames[frameIndex % it->frames.size()];
  }
  return cursors_.value(int(kind), QCursor(Qt::ArrowCursor));
}

std::size_t NativeCursorSet::frameCount(CursorKind kind) const {
  if (const auto it = animatedCursors_.constFind(int(kind));
      it != animatedCursors_.cend() && !it->frames.empty()) {
    return it->frames.size();
  }
  return cursors_.contains(int(kind)) ? 1u : 0u;
}

int NativeCursorSet::delayTicks(CursorKind kind) const {
  if (const auto it = animatedCursors_.constFind(int(kind)); it != animatedCursors_.cend())
    return it->delayTicks;
  return 0;
}

bool NativeCursorSet::hasLoadedAsset(CursorKind kind) const {
  return loadedAssets_.contains(int(kind));
}

NativeInputRouter::NativeInputRouter(QWidget *viewport, QWidget *keyScope, QObject *parent)
    : QObject(parent), viewport_(viewport), keyScope_(keyScope ? keyScope : viewport) {
  edgeScrollTimer_.setTimerType(Qt::PreciseTimer);
  edgeScrollTimer_.setInterval(16);
  connect(&edgeScrollTimer_, &QTimer::timeout, this, [this] {
    if (suspended_ || !edgeScrolling_ || !pointerInside_ || !viewport_ || leftDragOrigin_ ||
        middlePanLast_ || (edgeScrollDx_ == 0 && edgeScrollDy_ == 0)) {
      stopEdgeScroll();
      return;
    }
    if (adapter_.isPlaying && !adapter_.isPlaying()) {
      stopEdgeScroll();
      return;
    }
    invalidateLeftDoubleClick();
    Q_EMIT cameraPanRequested(edgeScrollDx_ * edgeScrollStep_, edgeScrollDy_ * edgeScrollStep_);
  });
  connect(&cursorAnimTimer_, &QTimer::timeout, this, &NativeInputRouter::advanceCursorAnimation);
  if (viewport_) {
    viewport_->setMouseTracking(true);
    viewport_->installEventFilter(this);
    rubberBand_ = new QRubberBand(QRubberBand::Rectangle, viewport_);
    rubberBand_->hide();
  }
  if (keyScope_ && keyScope_ != viewport_) {
    keyScope_->installEventFilter(this);
  }
  if (auto *guiApp = qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
    connect(guiApp, &QGuiApplication::applicationStateChanged, this,
            [this](Qt::ApplicationState state) {
              if (state != Qt::ApplicationActive) {
                pointerInside_ = false;
                resetTransientState();
                if (hoveredUnit_.has_value()) {
                  hoveredUnit_.reset();
                  Q_EMIT hoverChanged(std::nullopt, lastHoverPos_);
                }
                applyCursor(CursorKind::normal);
              }
            });
  }
}

NativeInputRouter::~NativeInputRouter() {
  if (viewport_)
    viewport_->removeEventFilter(this);
  if (keyScope_ && keyScope_ != viewport_)
    keyScope_->removeEventFilter(this);
}

void NativeInputRouter::setPickAdapter(ViewportPickAdapter adapter) {
  adapter_ = std::move(adapter);
  refreshCursor();
}

void NativeInputRouter::setCursorSet(NativeCursorSet cursors) {
  cursors_ = std::move(cursors);
  cursorAnimFrame_ = 0u;
  if (viewport_)
    viewport_->setCursor(cursors_.cursorFor(currentCursor_, cursorAnimFrame_));
  syncCursorAnimationTimer();
}

int NativeInputRouter::loadCursorsFromDirectory(const std::filesystem::path &directory) {
  const int loaded = cursors_.loadFromDirectory(directory);
  cursorAnimFrame_ = 0u;
  if (viewport_)
    viewport_->setCursor(cursors_.cursorFor(currentCursor_, cursorAnimFrame_));
  syncCursorAnimationTimer();
  return loaded;
}

void NativeInputRouter::advanceCursorAnimation() {
  if (suspended_ || !viewport_) {
    cursorAnimTimer_.stop();
    return;
  }
  const std::size_t count = cursors_.frameCount(currentCursor_);
  if (count <= 1u) {
    cursorAnimTimer_.stop();
    return;
  }
  cursorAnimFrame_ = (cursorAnimFrame_ + 1u) % count;
  viewport_->setCursor(cursors_.cursorFor(currentCursor_, cursorAnimFrame_));
}

void NativeInputRouter::syncCursorAnimationTimer() {
  if (suspended_ || !viewport_) {
    cursorAnimTimer_.stop();
    return;
  }
  const std::size_t count = cursors_.frameCount(currentCursor_);
  if (count <= 1u) {
    cursorAnimTimer_.stop();
    return;
  }
  // CFG/cursors.cfg Delay is in 20 Hz game ticks (50 ms per tick).
  const int intervalMs = std::max(1, cursors_.delayTicks(currentCursor_)) * 50;
  if (!cursorAnimTimer_.isActive() || cursorAnimTimer_.interval() != intervalMs)
    cursorAnimTimer_.start(intervalMs);
}

void NativeInputRouter::setSuspended(bool suspended) {
  if (suspended_ == suspended)
    return;
  suspended_ = suspended;
  if (suspended_) {
    resetTransientState();
    if (hoveredUnit_.has_value()) {
      hoveredUnit_.reset();
      Q_EMIT hoverChanged(std::nullopt, lastHoverPos_);
    }
    applyCursor(CursorKind::normal);
  } else {
    refreshCursor();
  }
}

void NativeInputRouter::setEdgeScrollingEnabled(bool enabled) {
  if (edgeScrolling_ == enabled)
    return;
  edgeScrolling_ = enabled;
  if (!edgeScrolling_) {
    stopEdgeScroll();
    refreshCursor();
  } else if (pointerInside_ && !suspended_) {
    updateEdgeScroll(lastHoverPos_);
  }
}

void NativeInputRouter::setEdgeScrollMargin(int pixels) {
  edgeScrollMargin_ = std::clamp(pixels, 1, 128);
  if (pointerInside_ && !suspended_)
    updateEdgeScroll(lastHoverPos_);
}

void NativeInputRouter::setEdgeScrollStep(int pixels) {
  edgeScrollStep_ = std::clamp(pixels, 1, 256);
}

void NativeInputRouter::setEdgeScrollIntervalMs(int ms) {
  edgeScrollTimer_.setInterval(std::clamp(ms, 8, 500));
}

void NativeInputRouter::stopEdgeScroll() {
  edgeScrollTimer_.stop();
  edgeScrollDx_ = 0;
  edgeScrollDy_ = 0;
}

CursorKind NativeInputRouter::scrollCursorFor(int dx, int dy) {
  if (dx < 0 && dy < 0)
    return CursorKind::scrollUpLeft;
  if (dx > 0 && dy < 0)
    return CursorKind::scrollUpRight;
  if (dx < 0 && dy > 0)
    return CursorKind::scrollDownLeft;
  if (dx > 0 && dy > 0)
    return CursorKind::scrollDownRight;
  if (dx < 0)
    return CursorKind::scrollLeft;
  if (dx > 0)
    return CursorKind::scrollRight;
  if (dy < 0)
    return CursorKind::scrollUp;
  if (dy > 0)
    return CursorKind::scrollDown;
  return CursorKind::normal;
}

void NativeInputRouter::updateEdgeScroll(const QPoint &pos) {
  if (suspended_ || !edgeScrolling_ || !pointerInside_ || !viewport_ || leftDragOrigin_ ||
      middlePanLast_ || (adapter_.isPlaying && !adapter_.isPlaying())) {
    stopEdgeScroll();
    return;
  }
  QRect bounds = adapter_.activeViewportRect ? adapter_.activeViewportRect() : QRect();
  if (bounds.width() <= 0 || bounds.height() <= 0)
    bounds = viewport_->rect();
  if (bounds.width() <= 0 || bounds.height() <= 0) {
    stopEdgeScroll();
    return;
  }
  const int mx = std::min(edgeScrollMargin_, std::max(1, bounds.width() / 4));
  const int my = std::min(edgeScrollMargin_, std::max(1, bounds.height() / 4));
  int dx = 0;
  int dy = 0;
  if (pos.x() < bounds.left() + mx)
    dx = -1;
  else if (pos.x() > bounds.right() - mx)
    dx = 1;
  if (pos.y() < bounds.top() + my)
    dy = -1;
  else if (pos.y() > bounds.bottom() - my)
    dy = 1;

  edgeScrollDx_ = dx;
  edgeScrollDy_ = dy;
  if (dx != 0 || dy != 0) {
    if (!edgeScrollTimer_.isActive())
      edgeScrollTimer_.start();
  } else {
    edgeScrollTimer_.stop();
  }
}

void NativeInputRouter::resetTransientState() {
  stopEdgeScroll();
  leftDragOrigin_.reset();
  middlePanLast_.reset();
  middlePanResidualX_ = 0.0;
  middlePanResidualY_ = 0.0;
  lastLeftClickUnit_.reset();
  lastLeftClickEligibleForDbl_ = false;
  lastLeftClickTimer_.invalidate();
  if (rubberBand_)
    rubberBand_->hide();
}

void NativeInputRouter::invalidateLeftDoubleClick() {
  lastLeftClickUnit_.reset();
  lastLeftClickEligibleForDbl_ = false;
  lastLeftClickTimer_.restart();
}

void NativeInputRouter::refreshCursor() {
  if (suspended_ || !viewport_ || !pointerInside_)
    return;
  updateHover(lastHoverPos_);
}

void NativeInputRouter::syncCursor() {
  if (suspended_ || !viewport_ || !pointerInside_)
    return;
  const std::optional<UnitId> hit =
      adapter_.pickActor ? adapter_.pickActor(lastHoverPos_) : std::nullopt;
  const CursorKind nextCursor =
      (edgeScrollDx_ != 0 || edgeScrollDy_ != 0) ? scrollCursorFor(edgeScrollDx_, edgeScrollDy_)
                                                 : resolveCursorKind(lastHoverPos_, hit);
  applyCursor(nextCursor);
}

bool NativeInputRouter::textInputHasFocus() {
  QWidget *focus = QApplication::focusWidget();
  return qobject_cast<QLineEdit *>(focus) != nullptr ||
         qobject_cast<QTextEdit *>(focus) != nullptr ||
         qobject_cast<QPlainTextEdit *>(focus) != nullptr ||
         qobject_cast<QAbstractSpinBox *>(focus) != nullptr ||
         qobject_cast<QComboBox *>(focus) != nullptr;
}

bool NativeInputRouter::eventFilter(QObject *watched, QEvent *event) {
  if (suspended_)
    return QObject::eventFilter(watched, event);

  if (event->type() == QEvent::WindowDeactivate) {
    pointerInside_ = false;
    resetTransientState();
    applyCursor(CursorKind::normal);
    return false;
  }

  if (watched == viewport_ && handleViewportEvent(event))
    return true;

  if ((watched == keyScope_ || watched == viewport_) && event->type() == QEvent::KeyPress &&
      handleKeyEvent(event))
    return true;

  return QObject::eventFilter(watched, event);
}

bool NativeInputRouter::handleViewportEvent(QEvent *event) {
  switch (event->type()) {
  case QEvent::FocusOut:
  case QEvent::Hide: {
    if (event->type() == QEvent::Hide)
      pointerInside_ = false;
    resetTransientState();
    if (event->type() == QEvent::Hide && hoveredUnit_.has_value()) {
      hoveredUnit_.reset();
      Q_EMIT hoverChanged(std::nullopt, lastHoverPos_);
    }
    applyCursor(CursorKind::normal);
    return false;
  }
  case QEvent::Leave: {
    pointerInside_ = false;
    stopEdgeScroll();
    lastLeftClickUnit_.reset();
    lastLeftClickEligibleForDbl_ = false;
    lastLeftClickTimer_.invalidate();
    if (hoveredUnit_.has_value()) {
      hoveredUnit_.reset();
      Q_EMIT hoverChanged(std::nullopt, lastHoverPos_);
    }
    if (!leftDragOrigin_ && !middlePanLast_)
      applyCursor(CursorKind::normal);
    return false;
  }
  case QEvent::MouseMove: {
    const auto *mouse = static_cast<QMouseEvent *>(event);
    const QPoint pos = mouse->position().toPoint();
    pointerInside_ = true;
    lastHoverPos_ = pos;

    if (middlePanLast_ && (mouse->buttons() & Qt::MiddleButton)) {
      const QPoint delta = pos - *middlePanLast_;
      middlePanLast_ = pos;
      if (!delta.isNull()) {
        double scaleX = adapter_.panUnitsPerScenePixelX > 0.0 ? adapter_.panUnitsPerScenePixelX : 1.0;
        double scaleY = adapter_.panUnitsPerScenePixelY > 0.0 ? adapter_.panUnitsPerScenePixelY : 1.0;
        if (adapter_.sceneFrameSize && adapter_.activeViewportRect) {
          const QSize frame = adapter_.sceneFrameSize();
          const QRect imgRect = adapter_.activeViewportRect();
          if (frame.isValid() && !frame.isEmpty() && imgRect.isValid() && !imgRect.isEmpty()) {
            scaleX *= double(frame.width()) / double(imgRect.width());
            scaleY *= double(frame.height()) / double(imgRect.height());
          }
        }
        middlePanResidualX_ += double(-delta.x()) * scaleX;
        middlePanResidualY_ += double(-delta.y()) * scaleY;
        const int panX = int(std::trunc(middlePanResidualX_));
        const int panY = int(std::trunc(middlePanResidualY_));
        middlePanResidualX_ -= double(panX);
        middlePanResidualY_ -= double(panY);
        if (panX != 0 || panY != 0)
          Q_EMIT cameraPanRequested(panX, panY);
      }
      return true;
    }

    if (leftDragOrigin_) {
      const QRect area = QRect(*leftDragOrigin_, pos).normalized();
      const bool box = (pos - *leftDragOrigin_).manhattanLength() >= QApplication::startDragDistance();
      if (rubberBand_) {
        rubberBand_->setGeometry(area);
        rubberBand_->setVisible(box);
      }
      applyCursor(box ? CursorKind::dragBox : CursorKind::select);
      return true;
    }

    updateHover(pos);
    return false;
  }
  case QEvent::MouseButtonPress:
  case QEvent::MouseButtonDblClick: {
    const auto *mouse = static_cast<QMouseEvent *>(event);
    const QPoint pos = mouse->position().toPoint();
    pointerInside_ = true;
    lastHoverPos_ = pos;

    if (mouse->button() == Qt::MiddleButton) {
      stopEdgeScroll();
      invalidateLeftDoubleClick();
      middlePanLast_ = pos;
      middlePanResidualX_ = 0.0;
      middlePanResidualY_ = 0.0;
      applyCursor(CursorKind::dragBox);
      return true;
    }

    const auto aiming = adapter_.aimingSpellId ? adapter_.aimingSpellId() : std::nullopt;
    const auto directive =
        adapter_.activeDirective ? adapter_.activeDirective() : CommanderDirective::none;
    const bool commander = adapter_.isCommanderEnabled && adapter_.isCommanderEnabled();
    const bool shift = mouse->modifiers().testFlag(Qt::ShiftModifier);
    const bool hasAnyModifier =
        shift || mouse->modifiers().testFlag(Qt::ControlModifier) ||
        mouse->modifiers().testFlag(Qt::AltModifier);
    const bool isDoubleClick = (event->type() == QEvent::MouseButtonDblClick);

    if (mouse->button() == Qt::LeftButton) {
      if (aiming) {
        if (rightClickCancelsAim_) {
          invalidateLeftDoubleClick();
          Q_EMIT aimClickRequested(*aiming, pos);
          return true;
        }
        // Classic Magic & Mayhem controls (Chaos.exe 0x004fdad0, mode 2):
        // left-click cancels the armed spell (and selects a friendly unit if clicked).
        const auto hit = adapter_.pickActor ? adapter_.pickActor(pos) : std::nullopt;
        Q_EMIT cancelRequested();
        if (hit && (!adapter_.isFriendly || adapter_.isFriendly(*hit))) {
          if (!hasAnyModifier) {
            lastLeftClickUnit_ = hit;
            lastLeftClickEligibleForDbl_ = true;
            lastLeftClickTimer_.restart();
          } else {
            invalidateLeftDoubleClick();
          }
          Q_EMIT actorClickRequested(pos, shift);
        } else {
          invalidateLeftDoubleClick();
        }
        return true;
      }
      if (directive != CommanderDirective::none) {
        invalidateLeftDoubleClick();
        Q_EMIT directiveClickRequested(directive, pos);
        return true;
      }
      if (isDoubleClick && !hasAnyModifier) {
        const auto hit = adapter_.pickActor ? adapter_.pickActor(pos) : std::nullopt;
        const bool recentClick =
            lastLeftClickTimer_.isValid() &&
            lastLeftClickTimer_.elapsed() <= qint64(QApplication::doubleClickInterval());
        const bool pairValid =
            !recentClick ||
            (lastLeftClickEligibleForDbl_ &&
             (!adapter_.pickActor || (hit.has_value() && hit == lastLeftClickUnit_)));
        if (pairValid) {
          stopEdgeScroll();
          leftDragOrigin_.reset();
          if (rubberBand_)
            rubberBand_->hide();
          lastLeftClickUnit_.reset();
          lastLeftClickEligibleForDbl_ = false;
          lastLeftClickTimer_.invalidate();
          Q_EMIT actorDoubleClickRequested(pos);
          return true;
        }
      }
      if (commander) {
        stopEdgeScroll();
        leftDragOrigin_ = pos;
        return true;
      }
      if (!hasAnyModifier) {
        lastLeftClickUnit_ = adapter_.pickActor ? adapter_.pickActor(pos) : std::nullopt;
        lastLeftClickEligibleForDbl_ = !adapter_.pickActor || lastLeftClickUnit_.has_value();
        lastLeftClickTimer_.restart();
      } else {
        invalidateLeftDoubleClick();
      }
      Q_EMIT actorClickRequested(pos, shift);
      return true;
    }

    if (mouse->button() == Qt::RightButton) {
      resetTransientState();
      invalidateLeftDoubleClick();
      if (aiming.has_value()) {
        if (rightClickCancelsAim_) {
          Q_EMIT cancelRequested();
          return true;
        }
        // Classic Magic & Mayhem controls (Chaos.exe 0x004fdad0, mode 2):
        // right-clicking while a spell is armed casts it at the cursor instead of moving.
        Q_EMIT aimClickRequested(*aiming, pos);
        return true;
      }
      if (rightClickCancelsAim_ && directive != CommanderDirective::none) {
        Q_EMIT cancelRequested();
        return true;
      }
      Q_EMIT orderClickRequested(pos, shift);
      return true;
    }
    return false;
  }
  case QEvent::MouseButtonRelease: {
    const auto *mouse = static_cast<QMouseEvent *>(event);
    const QPoint pos = mouse->position().toPoint();
    lastHoverPos_ = pos;

    if (mouse->button() == Qt::MiddleButton && middlePanLast_) {
      middlePanLast_.reset();
      middlePanResidualX_ = 0.0;
      middlePanResidualY_ = 0.0;
      updateHover(pos);
      return true;
    }

    if (mouse->button() == Qt::LeftButton && leftDragOrigin_) {
      const QPoint start = *leftDragOrigin_;
      leftDragOrigin_.reset();
      if (rubberBand_)
        rubberBand_->hide();
      const QRect area = QRect(start, pos).normalized();
      const bool box = (pos - start).manhattanLength() >= QApplication::startDragDistance();
      if (box) {
        invalidateLeftDoubleClick();
        std::vector<UnitId> units =
            adapter_.pickBoxActors ? adapter_.pickBoxActors(area) : std::vector<UnitId>{};
        Q_EMIT boxSelectionRequested(std::move(units));
      } else {
        const bool shift = mouse->modifiers().testFlag(Qt::ShiftModifier);
        const bool hasAnyModifier =
            shift || mouse->modifiers().testFlag(Qt::ControlModifier) ||
            mouse->modifiers().testFlag(Qt::AltModifier);
        if (!hasAnyModifier) {
          lastLeftClickUnit_ = adapter_.pickActor ? adapter_.pickActor(pos) : std::nullopt;
          lastLeftClickEligibleForDbl_ = !adapter_.pickActor || lastLeftClickUnit_.has_value();
          lastLeftClickTimer_.restart();
        } else {
          invalidateLeftDoubleClick();
        }
        Q_EMIT actorClickRequested(pos, shift);
      }
      updateHover(pos);
      return true;
    }
    return false;
  }
  default:
    return false;
  }
}

bool NativeInputRouter::handleKeyEvent(QEvent *event) {
  if (textInputHasFocus())
    return false;
  invalidateLeftDoubleClick();
  const auto *key = static_cast<QKeyEvent *>(event);
  const int code = key->key();
  const Qt::KeyboardModifiers mods = key->modifiers();

  if (code == Qt::Key_Escape) {
    resetTransientState();
    Q_EMIT cancelRequested();
    return true;
  }

  // Arrow camera panning (unmodified arrows when not typing in text input;
  // leaves Shift+Left/Right free for timeline scrubbing in Replay mode).
  if (!(mods & (Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier))) {
    if (code == Qt::Key_Left) {
      Q_EMIT cameraPanRequested(-panStep_, 0);
      return true;
    }
    if (code == Qt::Key_Right) {
      Q_EMIT cameraPanRequested(panStep_, 0);
      return true;
    }
    if (code == Qt::Key_Up) {
      Q_EMIT cameraPanRequested(0, -panStep_);
      return true;
    }
    if (code == Qt::Key_Down) {
      Q_EMIT cameraPanRequested(0, panStep_);
      return true;
    }
  }

  // Camera rotation (, / . matching Chaos.exe, plus Q / E; honors reservedPanChords_
  // so Replay mode can bind , / . to timeline scrubbing while Q / E still rotate).
  if ((code == Qt::Key_Comma || code == Qt::Key_Q) &&
      !(mods & (Qt::ControlModifier | Qt::AltModifier)) &&
      !reservedPanChords_.contains(panChordKey(code, mods))) {
    Q_EMIT cameraRotateRequested(false);
    return true;
  }
  if ((code == Qt::Key_Period || code == Qt::Key_E) &&
      !(mods & (Qt::ControlModifier | Qt::AltModifier)) &&
      !reservedPanChords_.contains(panChordKey(code, mods))) {
    Q_EMIT cameraRotateRequested(true);
    return true;
  }

  // Optional WASD camera panning (honors reservedPanChords_).
  if (wasdPanning_ && !(mods & (Qt::ControlModifier | Qt::AltModifier)) &&
      !reservedPanChords_.contains(panChordKey(code, mods))) {
    if (code == Qt::Key_A) {
      Q_EMIT cameraPanRequested(-panStep_, 0);
      return true;
    }
    if (code == Qt::Key_D) {
      Q_EMIT cameraPanRequested(panStep_, 0);
      return true;
    }
    if (code == Qt::Key_W) {
      Q_EMIT cameraPanRequested(0, -panStep_);
      return true;
    }
    if (code == Qt::Key_S) {
      Q_EMIT cameraPanRequested(0, panStep_);
      return true;
    }
  }

  // Control group assignment (Ctrl+1..9; Ctrl+Shift+1..9 appends) and recall (Alt+1..9, or
  // plain 1..9 when controlGroupDigitMode_ is enabled). Rapid double-tap requests camera focus.
  if (code >= Qt::Key_1 && code <= Qt::Key_9) {
    const int group = code - Qt::Key_0;
    const bool ctrl = (mods & Qt::ControlModifier) != 0;
    const bool alt = (mods & Qt::AltModifier) != 0;
    const bool shift = (mods & Qt::ShiftModifier) != 0;
    if (ctrl && !alt) {
      Q_EMIT controlGroupAssignRequested(group, shift);
      return true;
    }
    if ((alt && !ctrl) || (!ctrl && !alt && controlGroupDigitMode_)) {
      const bool focusCamera =
          lastGroupRecallTimer_.isValid() && lastRecalledGroup_ == group &&
          lastGroupRecallTimer_.elapsed() <= qint64(groupDoubleTapMs_);
      lastRecalledGroup_ = group;
      lastGroupRecallTimer_.restart();
      Q_EMIT controlGroupRecallRequested(group, focusCamera);
      return true;
    }
    if (!ctrl && !alt) {
      Q_EMIT spellHotkeyRequested(QString::number(group));
      return true;
    }
  }

  // F2 / Tab cycles idle friendly creatures (matching IdleCreaturesOverlay).
  if ((code == Qt::Key_Tab || code == Qt::Key_F2) &&
      !(mods & (Qt::ControlModifier | Qt::AltModifier))) {
    Q_EMIT cycleIdleCreatureRequested();
    return true;
  }

  if (code == Qt::Key_Space && !(mods & (Qt::ControlModifier | Qt::AltModifier))) {
    Q_EMIT spaceActionRequested();
    return true;
  }

  if (code == Qt::Key_C && !(mods & (Qt::ControlModifier | Qt::AltModifier))) {
    Q_EMIT toggleCommanderRequested();
    return true;
  }

  if (!(mods & (Qt::ControlModifier | Qt::AltModifier))) {
    const bool commander = adapter_.isCommanderEnabled && adapter_.isCommanderEnabled();
    if (commander && code == Qt::Key_G) {
      Q_EMIT directiveHotkeyRequested(CommanderDirective::guard);
      return true;
    }
    if (commander && code == Qt::Key_P) {
      Q_EMIT directiveHotkeyRequested(CommanderDirective::patrol);
      return true;
    }
    if (commander && (code == Qt::Key_H || (!wasdPanning_ && code == Qt::Key_S))) {
      Q_EMIT directiveHotkeyRequested(CommanderDirective::stop);
      return true;
    }
  }

  return false;
}

void NativeInputRouter::updateHover(const QPoint &pos) {
  updateEdgeScroll(pos);
  const std::optional<UnitId> hit = adapter_.pickActor ? adapter_.pickActor(pos) : std::nullopt;
  const CursorKind nextCursor =
      (edgeScrollDx_ != 0 || edgeScrollDy_ != 0) ? scrollCursorFor(edgeScrollDx_, edgeScrollDy_)
                                                 : resolveCursorKind(pos, hit);
  applyCursor(nextCursor);
  if (hit != hoveredUnit_ || hit.has_value()) {
    hoveredUnit_ = hit;
    Q_EMIT hoverChanged(hoveredUnit_, pos);
  }
}

CursorKind NativeInputRouter::resolveCursorKind(const QPoint &pos,
                                              const std::optional<UnitId> &hit) const {
  const bool playing = !adapter_.isPlaying || adapter_.isPlaying();
  if (!playing)
    return CursorKind::normal;

  const auto aiming = adapter_.aimingSpellId ? adapter_.aimingSpellId() : std::nullopt;
  if (aiming) {
    if (adapter_.hasManaForSpell && !adapter_.hasManaForSpell(*aiming))
      return CursorKind::noMana;
    if (adapter_.isAimValid && !adapter_.isAimValid(*aiming, pos))
      return CursorKind::invalidTarget;
    return CursorKind::cast;
  }

  const auto directive =
      adapter_.activeDirective ? adapter_.activeDirective() : CommanderDirective::none;
  if (directive == CommanderDirective::guard) {
    if (hit && adapter_.isFriendly && adapter_.isFriendly(*hit))
      return CursorKind::guard;
    return hit ? CursorKind::invalidTarget : CursorKind::guard;
  }
  if (directive == CommanderDirective::patrol) {
    const bool ground = !adapter_.pickGround || adapter_.pickGround(pos).has_value();
    return ground ? CursorKind::patrol : CursorKind::invalidTarget;
  }

  const bool canOrder = adapter_.hasOrderableSelection && adapter_.hasOrderableSelection();
  if (hit) {
    if (canOrder && adapter_.isEnemy && adapter_.isEnemy(*hit))
      return CursorKind::attack;
    return CursorKind::select;
  }
  if (adapter_.resolveContextCursor) {
    if (const auto ctx = adapter_.resolveContextCursor(pos))
      return *ctx;
  }
  if (canOrder && adapter_.pickGround && adapter_.pickGround(pos).has_value())
    return CursorKind::move;

  return CursorKind::normal;
}

void NativeInputRouter::applyCursor(CursorKind kind) {
  if (currentCursor_ == kind)
    return;
  currentCursor_ = kind;
  cursorAnimFrame_ = 0u;
  if (viewport_)
    viewport_->setCursor(cursors_.cursorFor(kind, 0u));
  syncCursorAnimationTimer();
  Q_EMIT cursorKindChanged(kind);
}

} // namespace mnm::hud
