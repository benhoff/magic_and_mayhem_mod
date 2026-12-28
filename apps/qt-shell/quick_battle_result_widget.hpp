#pragma once
#include "menu_sprites.hpp"
#include <QImage>
#include <QWidget>
#include <array>
class QLabel;
class QPushButton;
class QuickBattleResultWidget final : public QWidget {
    Q_OBJECT
public:
    enum class Action { Spectate, Continue, Quit, WatchReplay };
    Q_ENUM(Action)
    enum class PrimaryAction { None, Spectate, Continue };
    struct Player {
        bool active = false;
        QString name;
        QString portraitText;
        int portraitIndex = -1; // Authentic wizard portrait index 0..11; -1 retains text fallback.
        int colourIndex = -1;   // Authentic wizard colour index 0..7; -1 retains gold frame.
        QString kills;
        QString deaths;
        QString handicapBonus;
        QString score;
    };
    static constexpr int kMaxPlayers = 8;
    static constexpr int kVisibleRowsPerPage = 4;
    struct Results {
        std::array<Player, kMaxPlayers> players{};
        PrimaryAction primaryAction = PrimaryAction::None;
        bool canQuit = true;
        QString matchStats;
        bool canWatchReplay = false;
    };
    explicit QuickBattleResultWidget(QWidget* parent = nullptr);
    bool loadAssets(const QString& root, QString* error = nullptr);
    void setResults(const Results& results);
    int page() const { return page_; }
    void setPage(int page);
    void focusFirstAction();
    QRect contentRect() const;
Q_SIGNALS:
    void actionRequested(QuickBattleResultWidget::Action action);
protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
private:
    void arrange();
    void refreshVisibleRows();
    void updatePortraitVisuals();
    Results results_;
    int page_ = 0;
    QImage background_;
    mnm::ui::MenuSpriteSheet portraitSprites_;
    std::array<QLabel*, 26> labels_{};
    std::array<QRect, 26> rectangles_{};
    std::array<int, 26> alignments_{};
    std::array<int, 26> fontSizes_{};
    std::array<QLabel*, 4> portraits_{};
    std::array<QRect, 4> portraitRectangles_{};
    std::array<QPushButton*, 3> buttons_{};
    std::array<QRect, 3> buttonRectangles_{};
    QLabel* matchStats_ = nullptr;
    QPushButton* watchReplay_ = nullptr;
    QPushButton* pageButton_ = nullptr;
};
