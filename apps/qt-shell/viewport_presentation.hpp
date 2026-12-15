#pragma once
#include "gl_viewport.hpp"
#include "gameplay_fps.hpp"
#include "creature_hover.hpp"
#include "native_cursor_presenter.hpp"
#include <QObject>
#include <QPointer>
#include <QElapsedTimer>
#include <QTimer>
#include <vector>
#include <functional>

class QPushButton;
class QToolBar;
class QLabel;
struct PresentationOptions {
    GlViewport::Scaling scaling=GlViewport::Scaling::Sharp;
    bool fullscreen=false;
};

// Host display policy only: never rebuilds game surfaces or changes engine preferences.
class ViewportPresentation final:public QObject {
public:
    ViewportPresentation(QWidget& window,GlViewport& viewport,PresentationOptions options={});
    ~ViewportPresentation() override;
    void addControls(QToolBar& toolbar);
    void hideInFullscreen(QWidget& widget);
    void setFullscreen(bool enabled);
    void setFpsVisible(bool enabled);
    void setCreatureTitlesVisible(bool enabled);
    int loadCursorsFromDirectory(const QString& directory);
    void setNativeCursorEnabled(bool enabled);
    bool nativeCursorActive() const { return nativeCursorEnabled_ && loadedCursors_ > 0; }
    void setRichHoverActive(bool active);
    void setEdgeScrollDirection(int dx,int dy);
    void setPausedBannerVisible(bool visible);
    // Session supplies semantic progress; widgets never read engine storage.
    std::function<std::optional<GameplayFpsProgress>()> gameplayProgress;
    std::function<std::optional<CreatureHover>()> creatureHover;
    std::function<bool()> decoupledHover;
    std::function<std::optional<CursorShapeState>()> cursorShape;
    void show();
protected:
    bool eventFilter(QObject* object,QEvent* event) override;
private:
    QWidget& window_;
    GlViewport& viewport_;
    QPointer<QPushButton> fullscreenButton_;
    QPointer<QPushButton> fpsButton_;
    QPointer<QLabel> fpsLabel_;
    QTimer fpsTimer_;
    QElapsedTimer fpsClock_;
    quint64 fpsFrames_=0;
    bool fpsEnabled_=false;
    std::optional<GameplayFpsProgress> gameplayPrevious_;
    bool hasFrame() const;
    void resetFps();
    void updateFps();
    QPointer<QLabel> creatureLabel_;
    QPointer<QLabel> pausedLabel_;
    bool pausedBannerVisible_=false;
    void layoutPausedBanner();
    QTimer hoverTimer_;
    bool creatureTitlesVisible_=true;
    QElapsedTimer hoverClock_,hoverPublication_;
    std::optional<CreatureHover> hover_;
    QPoint hoverOrigin_;
    void resetHover();
    void updateHover();
    void updateNativeCursor();
    NativeCursorPresenter cursorPresenter_;
    bool nativeCursorEnabled_=true;
    int loadedCursors_=0;
    bool richHoverActive_=false;
    std::pair<int,int> edgeScrollDirection_{0,0};
    bool startFullscreen_=false;
    Qt::WindowStates previousState_;
    QRect previousGeometry_;
    bool fullscreenActive_=false;
    bool chromeUpdateQueued_=false,repaintQueued_=false;
    void updateChrome();
    void scheduleChromeUpdate(bool repaint=false);
    struct Chrome {QPointer<QWidget> widget;bool hidden=false;};
    std::vector<Chrome> chrome_;
};
