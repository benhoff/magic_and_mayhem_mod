#pragma once
#include "menu_sprites.hpp"
#include "realm_viewer_visuals.hpp"
#include <QCursor>
#include <QHash>
#include <QMetaType>
#include <QWidget>
#include <array>
#include <optional>
#include <vector>
class QLabel;
class QTimer;
class RealmViewerWidget final : public QWidget {
    Q_OBJECT
public:
    enum class Realm { Celtic, Greek, Medieval };
    Q_ENUM(Realm)
    enum class AuxiliaryAction { Spellbox, Grimoire, Character, Options, SpellResearch };
    Q_ENUM(AuxiliaryAction)
    struct Result {
        quint32 experience=0;
        int difficulty=0; // Initiate, Apprentice, Adept, Wizard.
        quint32 maxExperience=0; // 0 = unknown/omitted; >0 displays earned/max XP.
    };
    struct Ingredient {
        QString id,name;
        bool collected=false;
    };
    struct Artifact {
        QString id,name;
        bool collected=false;
    };
    struct MapWizard {
        int wizardIndex=0;
        int iconIndex=0;
        int locationArtwork=1;
        bool isPlayer=false;
        bool ownsLocation=false;
        bool visible=true;
        QString name;
    };
    struct Region {
        QString id,name;int artworkNumber=1;QPoint flagPosition;int flagArtworkIndex=0;
        bool available=true;std::array<bool,3> auxiliaryAvailable{true,true,true};
        bool completed=false;
        bool completionKnown=false;
        bool replayAvailable=false; // Supplied by the campaign service independently of travel.
        std::optional<Result> result=std::nullopt;
        // Absence means unknown history; an empty list means no ingredients.
        std::optional<QVector<Ingredient>> ingredients=std::nullopt;
        // Optional persistent artifacts/relics on this map (e.g. Grail, Fleece, Tablet, Boots, Pipes, Runes).
        std::optional<QVector<Artifact>> artifacts=std::nullopt;
        // Authentic campaign map extensions (default values preserve preview compatibility).
        int flagAnimationSequence=-1; // >=0 selects flags.ani sequence 0..37 directly.
        std::optional<QPoint> flagAnchor=std::nullopt; // Authentic FP header flagpole anchor.
        bool showFlag=true;
        bool isShipNode=false;
        int shipTargetRealm=-1; // 0..2 when clicking this ship sails to another realm.
        QString ownerName={};
    };
    struct Campaign {
        QString id,name;
        std::array<QVector<Region>,3> regions;
        std::array<int,3> regionLimits{8,12,16}; // Caller-supplied bounded display capacity, at most19.
        std::array<bool,3> realmAvailable{true,true,true};
        std::array<bool,5> auxiliaryAvailable{true,true,true,true,true};
        Realm realm=Realm::Celtic;
        std::array<QString,3> selectedRegionIds{};
        // Authentic campaign map extensions (default off for existing preview tests).
        bool authenticChrome=false;
        std::array<QVector<MapWizard>,3> wizards{};
    };
    struct Request {QString campaignId,regionId;Realm realm=Realm::Celtic;int artworkNumber=1;};
    explicit RealmViewerWidget(QWidget* parent=nullptr);
    bool loadAssets(const QString& root,QString* error=nullptr);
    bool setCampaign(const Campaign&,QString* error=nullptr);
    Campaign campaign() const {return campaign_;}
    bool selectRegion(const QString& id,QString* error=nullptr);
    bool selectRealm(Realm realm,QString* error=nullptr);
    void setInstantTravel(bool instant) {instantTravel_=instant;}
    bool isTraveling() const {return !travelPath_.isEmpty();}
    void setSmoothScaling(bool smooth);
    bool smoothScaling() const {return smoothScaling_;}
    bool hasCustomCursors() const {return !customCursors_.isEmpty();}
    QString activeCanvasTooltipTitle() const {return hoveredCanvasTitle_;}
    QStringList activeCanvasTooltipLines() const {return hoveredCanvasLines_;}
    QString activeBorderRegionId() const;
    QRect contentRect() const;
    QString regionAt(const QPoint& widgetPoint) const;
    // One bounded native presentation tick; also permits deterministic tests.
    void advanceAnimation();
    void focusFirstControl();
signals:
    void regionRequested(const RealmViewerWidget::Request&);
    void replayRequested(const RealmViewerWidget::Request&);
    void regionBlocked(const QString& regionId);
    void shipTravelRequested(RealmViewerWidget::Realm targetRealm);
    void selectionChanged(const QString& regionId);
    void realmChanged(RealmViewerWidget::Realm);
    void auxiliaryRequested(RealmViewerWidget::AuxiliaryAction);
    void cancelled();
protected:
    bool event(QEvent*) override;
    bool eventFilter(QObject*,QEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void leaveEvent(QEvent*) override;
    void showEvent(QShowEvent*) override;
    void hideEvent(QHideEvent*) override;
private:
    static bool valid(const Campaign&);
    static QString regionTooltip(const Region&);
    const Region* selected() const;
    const Region* findRegionById(int realm,const QString& id) const;
    const Region* findRegionByArtwork(int realm,int artwork) const;
    void enter();void populate();void arrange();
    void replay();
    void refreshFlags();
    void refreshChromeSprites();
    void updateHeadingText();
    void updateHoverCursor();
    void updateCanvasTooltipState();
    void paintCanvasTooltip(QPainter& p) const;
    QPoint widgetToMapPoint(const QPoint& widgetPoint) const;
    void startOrCompleteTravel(const Region& target,bool openOnArrival);
    void finishTravel(bool triggerAction);
    void cancelTravel();
    void activateRegionNow(const Region& region);
    void handleRegionClick(const QString& id);
    void handleRegionDoubleClick(const QString& id);
    bool shouldDrawBorderForRegion(const Region& region) const;
    void cycleRealmBy(int delta);
    Campaign campaign_;
    std::array<QImage,3> maps_{};
    mnm::ui::MenuSpriteSheet flags_;
    mnm::ui::MenuSpriteSheet rlmButtons_;
    mnm::ui::MenuSpriteSheet sharedButtons_;
    mnm::ui::RealmViewerVisuals visuals_;
    struct AnimatedCursorSpec {
        std::vector<QCursor> frames;
        int delayTicks=2;
    };
    QHash<int,AnimatedCursorSpec> customCursors_;
    bool smoothScaling_=true;
    QTimer* animationTimer_=nullptr;
    quint64 animationTick_=0;
    QString hoveredRegion_;
    QString hoveredChromeTooltip_;
    QPoint hoverMapPos_{-1,-1};
    QString hoveredCanvasTitle_;
    QStringList hoveredCanvasLines_;
    bool instantTravel_=false;
    QVector<QPoint> travelPath_;
    int travelPathIndex_=0;
    QString travelTargetRegionId_;
    int travelTargetArtwork_=0;
    bool travelOpenOnArrival_=false;
    std::array<QPushButton*,3> realms_{};
    QVector<mnm::ui::SpriteButton*> regions_;
    std::array<QPushButton*,5> auxiliary_{};
    mnm::ui::SpriteButton* enter_=nullptr;
    mnm::ui::SpriteButton* cancel_=nullptr;
    mnm::ui::SpriteButton* replay_=nullptr;
    QLabel* heading_=nullptr;
};
Q_DECLARE_METATYPE(RealmViewerWidget::Request)
Q_DECLARE_METATYPE(RealmViewerWidget::Realm)
