#pragma once
#include "menu_sprites.hpp"
#include "realm_viewer_visuals.hpp"
#include <QMetaType>
#include <QWidget>
#include <array>
#include <optional>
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
    };
    struct Ingredient {
        QString id,name;
        bool collected=false;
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
    };
    struct Campaign {
        QString id,name;
        std::array<QVector<Region>,3> regions;
        std::array<int,3> regionLimits{8,12,16}; // Caller-supplied bounded display capacity, at most19.
        std::array<bool,3> realmAvailable{true,true,true};
        std::array<bool,5> auxiliaryAvailable{true,true,true,true,true};
        Realm realm=Realm::Celtic;
        std::array<QString,3> selectedRegionIds{};
    };
    struct Request {QString campaignId,regionId;Realm realm=Realm::Celtic;int artworkNumber=1;};
    explicit RealmViewerWidget(QWidget* parent=nullptr);
    bool loadAssets(const QString& root,QString* error=nullptr);
    bool setCampaign(const Campaign&,QString* error=nullptr);
    Campaign campaign() const {return campaign_;}
    bool selectRegion(const QString& id,QString* error=nullptr);
    bool selectRealm(Realm realm,QString* error=nullptr);
    QRect contentRect() const;
    QString regionAt(const QPoint& widgetPoint) const;
    // One bounded native presentation tick; also permits deterministic tests.
    void advanceAnimation();
    void focusFirstControl();
signals:
    void regionRequested(const RealmViewerWidget::Request&);
    void replayRequested(const RealmViewerWidget::Request&);
    void selectionChanged(const QString& regionId);
    void realmChanged(RealmViewerWidget::Realm);
    void auxiliaryRequested(RealmViewerWidget::AuxiliaryAction);
    void cancelled();
protected:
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
    void enter();void populate();void arrange();
    void replay();
    void refreshFlags();
    Campaign campaign_;
    std::array<QImage,3> maps_{};
    mnm::ui::MenuSpriteSheet flags_;
    mnm::ui::RealmViewerVisuals visuals_;
    QTimer* animationTimer_=nullptr;
    quint64 animationTick_=0;
    QString hoveredRegion_;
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
