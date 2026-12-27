#pragma once

#include "hud_snapshot.hpp"
#include <QCursor>
#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QRect>
#include <QSet>
#include <QSize>
#include <QTimer>
#include <filesystem>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

class QRubberBand;
class QWidget;

namespace mnm::hud {

// Bounded native Windows .cur loader with Qt fallback cursors.
// Never invokes Win32 APIs or Wine.
class NativeCursorSet {
public:
  NativeCursorSet();

  // Load installed .cur files from <directory> (e.g. <install>/Cursors).
  // Missing files retain their clean Qt fallback cursors; returns count loaded.
  int loadFromDirectory(const std::filesystem::path &directory);

  // Register a multi-frame animated cursor (e.g. sliced from CFG/cursors.cfg + cursors.bmp).
  void setAnimatedCursor(CursorKind kind, std::vector<QCursor> frames, int delayTicks);

  // Decode a single Windows .cur file buffer into a QCursor.
  static std::optional<QCursor> decodeCurBytes(const std::vector<std::uint8_t> &bytes);

  QCursor cursorFor(CursorKind kind, std::size_t frameIndex = 0u) const;
  std::size_t frameCount(CursorKind kind) const;
  int delayTicks(CursorKind kind) const;
  bool hasLoadedAsset(CursorKind kind) const;

private:
  struct AnimatedEntry {
    std::vector<QCursor> frames;
    int delayTicks = 0;
  };
  QHash<int, QCursor> cursors_;
  QHash<int, AnimatedEntry> animatedCursors_;
  QSet<int> loadedAssets_;
};

// Pure semantic picking/query adapter between NativeInputRouter and any scene owner
// (e.g. EncounterScene or a future native campaign SessionController).
struct ViewportPickAdapter {
  std::function<std::optional<UnitId>(QPoint)> pickActor;
  std::function<std::optional<CellCoord>(QPoint)> pickGround;
  std::function<std::vector<UnitId>(QRect)> pickBoxActors;
  std::function<bool(UnitId)> isFriendly;
  std::function<bool(UnitId)> isEnemy;
  std::function<bool()> hasOrderableSelection;
  std::function<bool()> isPlaying;
  std::function<bool()> isCommanderEnabled;
  std::function<std::optional<unsigned>()> aimingSpellId;
  std::function<bool(unsigned)> hasManaForSpell;
  std::function<bool(unsigned, QPoint)> isAimValid;
  std::function<CommanderDirective()> activeDirective;
  // Optional contextual hover cursor override (e.g. chests, pickups, destructibles, open portals).
  std::function<std::optional<CursorKind>(QPoint)> resolveContextCursor;
  // Optional active battlefield image rectangle inside the viewport (for letterboxed/pillarboxed
  // widescreen or integer-scaled displays). Falls back to viewport_->rect() when unset/empty.
  std::function<QRect()> activeViewportRect;
  // Optional logical scene framebuffer dimensions (e.g. 640x480 or 800x600) so middle-mouse drag
  // panning translates widget-pixel deltas 1:1 into scene pixels across zoom/scaling modes.
  std::function<QSize()> sceneFrameSize;
  // Conversion from logical scene pixels to cameraPanRequested units (e.g. 0.5, 1.0 for
  // Chaos.exe's 2:1 isometric scrollTerrainCamera where 1 horizontal unit shifts 2 scene pixels).
  double panUnitsPerScenePixelX = 1.0;
  double panUnitsPerScenePixelY = 1.0;
};

// Direct Qt mouse/keyboard input router replacing Wine/X11 InputForwarder for
// native sessions. Translates viewport pointer & keyboard events into semantic
// picking, camera pan/rotate, selection, ordering, and spell-casting signals.
class NativeInputRouter final : public QObject {
  Q_OBJECT

public:
  explicit NativeInputRouter(QWidget *viewport, QWidget *keyScope = nullptr, QObject *parent = nullptr);
  ~NativeInputRouter() override;

  void setPickAdapter(ViewportPickAdapter adapter);
  void setCursorSet(NativeCursorSet cursors);
  const NativeCursorSet &cursorSet() const { return cursors_; }
  int loadCursorsFromDirectory(const std::filesystem::path &directory);
  void advanceCursorAnimation();
  std::size_t currentCursorFrame() const { return cursorAnimFrame_; }

  void setSuspended(bool suspended);
  bool isSuspended() const { return suspended_; }

  void setWasdPanning(bool enabled) { wasdPanning_ = enabled; }
  bool wasdPanning() const { return wasdPanning_; }

  void setPanStep(int pixels) { panStep_ = pixels > 0 ? pixels : 32; }
  int panStep() const { return panStep_; }

  void setEdgeScrollingEnabled(bool enabled);
  bool edgeScrollingEnabled() const { return edgeScrolling_; }

  void setEdgeScrollMargin(int pixels);
  int edgeScrollMargin() const { return edgeScrollMargin_; }

  void setEdgeScrollStep(int pixels);
  int edgeScrollStep() const { return edgeScrollStep_; }

  void setEdgeScrollIntervalMs(int ms);
  int edgeScrollIntervalMs() const { return edgeScrollTimer_.interval(); }

  std::pair<int, int> edgeScrollDirection() const { return {edgeScrollDx_, edgeScrollDy_}; }

  void setRightClickCancelsAim(bool cancel) { rightClickCancelsAim_ = cancel; }
  void setReservedPanChords(const QSet<int> &chords) { reservedPanChords_ = chords; }
  void setControlGroupDigitMode(bool digitsRecallGroups) {
    controlGroupDigitMode_ = digitsRecallGroups;
  }
  bool controlGroupDigitMode() const { return controlGroupDigitMode_; }
  void setGroupDoubleTapMs(int ms) { groupDoubleTapMs_ = ms > 0 ? ms : 400; }

  // Cancel any in-progress box drag or middle-pan without emitting cancelRequested.
  void resetTransientState();
  // Re-evaluate hover & contextual cursor at the last known viewport coordinate.
  void refreshCursor();
  // Re-evaluate and apply the cursor icon at the last hover position without emitting hoverChanged.
  void syncCursor();

  CursorKind currentCursorKind() const { return currentCursor_; }
  std::optional<UnitId> hoveredUnit() const { return hoveredUnit_; }
  QPoint lastHoverPosition() const { return lastHoverPos_; }

Q_SIGNALS:
  void actorClickRequested(QPoint pos, bool shiftToggle);
  void actorDoubleClickRequested(QPoint pos);
  void boxSelectionRequested(std::vector<mnm::hud::UnitId> units);
  void orderClickRequested(QPoint pos, bool queued);
  void aimClickRequested(unsigned spellId, QPoint pos);
  void directiveClickRequested(mnm::hud::CommanderDirective directive, QPoint pos);
  void hoverChanged(std::optional<mnm::hud::UnitId> unit, QPoint pos);
  void cursorKindChanged(mnm::hud::CursorKind kind);
  void cameraPanRequested(int dx, int dy);
  void cameraRotateRequested(bool clockwise);
  void spellHotkeyRequested(const QString &hotkey);
  void directiveHotkeyRequested(mnm::hud::CommanderDirective directive);
  void toggleCommanderRequested();
  void spaceActionRequested();
  void cancelRequested();
  void controlGroupAssignRequested(int group, bool append);
  void controlGroupRecallRequested(int group, bool focusCamera);
  void cycleIdleCreatureRequested();

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  bool handleViewportEvent(QEvent *event);
  bool handleKeyEvent(QEvent *event);
  void updateHover(const QPoint &pos);
  void updateEdgeScroll(const QPoint &pos);
  void stopEdgeScroll();
  static CursorKind scrollCursorFor(int dx, int dy);
  CursorKind resolveCursorKind(const QPoint &pos, const std::optional<UnitId> &hit) const;
  void applyCursor(CursorKind kind);
  void syncCursorAnimationTimer();
  void invalidateLeftDoubleClick();
  static bool textInputHasFocus();

  QPointer<QWidget> viewport_;
  QPointer<QWidget> keyScope_;
  QPointer<QRubberBand> rubberBand_;
  ViewportPickAdapter adapter_;
  NativeCursorSet cursors_;
  QTimer edgeScrollTimer_;
  QTimer cursorAnimTimer_;
  std::size_t cursorAnimFrame_ = 0u;

  bool suspended_ = false;
  bool wasdPanning_ = true;
  bool edgeScrolling_ = true;
  bool rightClickCancelsAim_ = false;
  bool controlGroupDigitMode_ = false;
  int groupDoubleTapMs_ = 400;
  int lastRecalledGroup_ = 0;
  QElapsedTimer lastGroupRecallTimer_;
  int panStep_ = 32;
  int edgeScrollMargin_ = 12;
  int edgeScrollStep_ = 8;
  int edgeScrollDx_ = 0;
  int edgeScrollDy_ = 0;
  QSet<int> reservedPanChords_;

  std::optional<QPoint> leftDragOrigin_;
  std::optional<QPoint> middlePanLast_;
  double middlePanResidualX_ = 0.0;
  double middlePanResidualY_ = 0.0;
  std::optional<UnitId> lastLeftClickUnit_;
  bool lastLeftClickEligibleForDbl_ = false;
  QElapsedTimer lastLeftClickTimer_;
  std::optional<UnitId> hoveredUnit_;
  QPoint lastHoverPos_;
  bool pointerInside_ = false;
  CursorKind currentCursor_ = CursorKind::normal;
};

} // namespace mnm::hud
