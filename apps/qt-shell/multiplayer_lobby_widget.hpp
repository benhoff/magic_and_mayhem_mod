#pragma once
#include "../../assets/ui_config_catalog.hpp"
#include <QImage>
#include "menu_sprites.hpp"
#include <QMetaType>
#include <QWidget>
#include <QVector>
#include <array>
class QLabel;
class QPushButton;
class QSlider;
class QPlainTextEdit;
class QLineEdit;
class MultiplayerLobbyWidget final : public QWidget {
    Q_OBJECT
public:
    // Native presentation order follows visible rows, not recovered engine fields.
    enum class Rule { Mana, Health, MagicItems, SelectionTime, LawTalismans,
        NeutralTalismans, ChaosTalismans, GameTime, Lives, PlacesOfPower,
        ManaSprites, Artefacts, ControlLimit };
    Q_ENUM(Rule)
    enum class Mode { Host, Join };
    Q_ENUM(Mode)
    struct Message { QString sender, text; };
    struct Player {
        bool active = false;
        QString name, portraitId, portraitText, colourId, colourText;
        int handicap = 0;
        int portraitIndex = -1, colourIndex = -1; // Explicit artwork selections; -1 retains text.
        bool isAi = false;
        bool isReady = false;
        int team = -1; // -1 = Free-For-All (no badge), 0 = Team 1, 1 = Team 2
    };
    static constexpr int kMaxPlayers = 8;
    static constexpr int kVisibleSlotsPerPage = 4;
    struct Lobby {
        QString sessionId, gameName, mapId, mapName;
        int localSlot = 0;
        bool localReady = false;
        std::array<Player,kMaxPlayers> players{};
        std::array<int,13> values{50,100,0,30,0,0,0,0,1,0,0,0,0};
    };
    explicit MultiplayerLobbyWidget(Mode mode, QWidget* parent = nullptr);
    Mode mode() const { return mode_; }
    int slotPage() const { return slotPage_; }
    void setSlotPage(int page);
    bool setMessages(const QVector<Message>& messages, QString* error = nullptr);
    bool appendMessage(const Message& message, QString* error = nullptr);
    QVector<Message> messages() const { return messages_; }
    void clearChat();
    bool loadAssets(const QString& root, QString* error = nullptr);
    // Exact Chaos.exe 0x004ba850 (QuickBattleMP::LoadDefaults): clamp and apply
    // [DEFAULTS-MULTIPLAYER] rules from CFG/QuickBattleSetup.cfg to the 13 lobby sliders.
    void applyQuickBattleDefaults(const mnm::assets::QuickBattleDefaults& defaults);
    bool setLobby(const Lobby& setup, QString* error = nullptr);
    Lobby lobby() const;
    void setLiveViewOnly(bool enabled);
    QRect contentRect() const;
    void focusFirstControl();
signals:
    void startRequested(const MultiplayerLobbyWidget::Lobby& setup);
    void readyRequested(bool ready);
    void chatRequested(const QString& text);
    void mapRequested();
    void playerChangeRequested(int slot);
    void colourChangeRequested(int slot);
    void playerRemovalRequested(int slot);
    void teamChangeRequested(int slot);
    void ruleValueChanged(int ruleIndex, int value);
    void handicapChanged(int slot, int handicap);
    void cancelled();
protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void keyPressEvent(QKeyEvent*) override;
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
private:
    bool validLobby(const Lobby&, const std::array<int,17>& minimum,
                    const std::array<int,17>& maximum, const std::array<int,17>& step) const;
    void populate();
    void start();
    void arrange();
    const Mode mode_;
    bool liveViewOnly_=false;
    int slotPage_=0;
    Lobby lobby_;
    QVector<Message> messages_;
    QPlainTextEdit* chat_ = nullptr;
    QLineEdit* composer_ = nullptr;
    QRect chatRectangle_, composerRectangle_;
    void sendChat();
    void displayMessages();
    QImage background_;
    mnm::ui::MenuSpriteSheet sprites_;
    QString noPlayer_ = "No Player";
    std::array<QLabel*,40> labels_{};
    std::array<QRect,40> labelRectangles_{};
    std::array<QSlider*,17> sliders_{};
    std::array<QRect,17> sliderRectangles_{};
    std::array<int,17> minimum_{50,100,0,30,0,0,0,0,1,0,0,0,0,0,0,0,0};
    std::array<int,17> maximum_{200,800,21,3000,7,7,7,240,20,15,50,50,30,50,50,50,50};
    std::array<int,17> step_{10,20,1,10,1,1,1,5,1,1,1,5,1,5,5,5,5};
    std::array<QPushButton*,4> portraits_{}, colours_{};
    std::array<QRect,4> portraitRectangles_{},colourRectangles_{};
    std::array<QPushButton*,4> remove_{};
    std::array<QRect,4> removeRectangles_{};
    std::array<QPushButton*,4> teamButtons_{};
    std::array<QRect,4> teamRectangles_{};
    QPushButton* slotPageButton_ = nullptr;
    QRect slotPageRectangle_{25,302,350,21};
    QPushButton* cancel_ = nullptr;
    QPushButton* start_ = nullptr;
    QPushButton* map_ = nullptr;
    QRect cancelRectangle_,startRectangle_,mapRectangle_;
};
Q_DECLARE_METATYPE(MultiplayerLobbyWidget::Lobby)
