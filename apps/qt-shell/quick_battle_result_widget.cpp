#include "quick_battle_result_widget.hpp"
#include "menu_assets.hpp"
#include <QFileInfo>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <stdexcept>
namespace {
constexpr const char* kPortraitSpriteRel =
    "Interface/MultiplayerBattleSetup/MultiPBattle Screen buttons 800-600.spr";
int alignment(const QString& value) {
    if (value=="LEFT") return Qt::AlignLeft | Qt::AlignVCenter;
    if (value=="RIGHT") return Qt::AlignRight | Qt::AlignVCenter;
    if (value=="MIDDLE" || value=="CENTRE") return Qt::AlignCenter;
    throw std::runtime_error("Invalid Quick Battle result alignment");
}
int fontSize(const QString& role) {
    if (role=="LARGE") return 26;
    if (role=="SMALL") return 20;
    throw std::runtime_error("Invalid Quick Battle result font role");
}
QString portraitBorderColour(int colourIndex) {
    static constexpr const char* kPalette[8] = {
        "#4d9e4d", // Green
        "#c9443e", // Red
        "#427fd1", // Blue
        "#9956c7", // Purple
        "#38a6a6", // Teal
        "#d9822b", // Orange
        "#d9b842", // Gold
        "#b5bec7", // Silver
    };
    if (colourIndex >= 0 && colourIndex < 8)
        return QString::fromLatin1(kPalette[colourIndex]);
    return QStringLiteral("#ac915a");
}
}
QuickBattleResultWidget::QuickBattleResultWidget(QWidget* parent) : QWidget(parent) {
    resize(800,600); setMinimumSize(320,240); setFocusPolicy(Qt::StrongFocus);
    setWindowTitle("Magic & Mayhem — Quick Battle results preview");
    for (int i=0;i<26;++i) {
        labels_[i]=new QLabel(this); labels_[i]->setObjectName(QString("quickResultText%1").arg(i+1));
        labels_[i]->setTextFormat(Qt::PlainText); labels_[i]->setStyleSheet("color: #3e2313; background: transparent;");
        fontSizes_[i]=26; alignments_[i]=Qt::AlignCenter;
    }
    for (int i=0;i<4;++i) {
        portraits_[i]=new QLabel(this); portraits_[i]->setObjectName(QString("quickResultPortrait%1").arg(i+1));
        portraits_[i]->setTextFormat(Qt::PlainText); portraits_[i]->setAlignment(Qt::AlignCenter); portraits_[i]->setWordWrap(true);
        portraits_[i]->setStyleSheet("color: #3e2313; background: transparent; border: 1px solid #ac915a;");
    }
    const std::array<const char*,3> names{"Spectate","Continue","Quit"};
    for (int i=0;i<3;++i) {
        buttons_[i]=new QPushButton(QString::fromLatin1(names[i]),this);
        buttons_[i]->setObjectName(QString("quickResultAction%1").arg(i));
        buttons_[i]->setStyleSheet(mnm::ui::menuButtonStyle()); buttons_[i]->setCursor(Qt::PointingHandCursor);
        connect(buttons_[i],&QPushButton::clicked,this,[this,i] {
            if (buttons_[i]->isEnabled()) Q_EMIT actionRequested(static_cast<Action>(i));
        });
    }
    matchStats_=new QLabel(this);
    matchStats_->setObjectName(QStringLiteral("quickResultMatchStats"));
    matchStats_->setTextFormat(Qt::PlainText);
    matchStats_->setAlignment(Qt::AlignCenter);
    matchStats_->setStyleSheet(QStringLiteral(
        "color: #3a2112; background: rgba(242, 226, 186, 155); "
        "border: 1px solid rgba(122, 86, 44, 150); border-radius: 4px; padding: 1px 8px;"));
    matchStats_->hide();
    watchReplay_=new QPushButton(QStringLiteral("Watch Replay"),this);
    watchReplay_->setObjectName(QStringLiteral("quickResultWatchReplay"));
    watchReplay_->setStyleSheet(QStringLiteral(
        "QPushButton { color: #f6e7c1; background: rgba(48, 34, 20, 220); "
        "border: 1px solid #c4a466; border-radius: 4px; padding: 2px 10px; font-weight: 700; }"
        "QPushButton:hover { background: rgba(76, 54, 30, 235); border-color: #ffe086; }"
        "QPushButton:pressed { background: rgba(34, 24, 14, 240); }"));
    watchReplay_->setCursor(Qt::PointingHandCursor);
    watchReplay_->setToolTip(QStringLiteral("Open the recorded MNMREP01 replay in Replay Viewer"));
    watchReplay_->hide();
    connect(watchReplay_,&QPushButton::clicked,this,[this] {
        if (watchReplay_->isEnabled()) Q_EMIT actionRequested(Action::WatchReplay);
    });
    pageButton_=new QPushButton(QStringLiteral("Players 1-4  ▸  5-8"),this);
    pageButton_->setObjectName(QStringLiteral("quickResultPageToggle"));
    pageButton_->setStyleSheet(QStringLiteral(
        "QPushButton { color: #3e2313; background: rgba(212, 184, 128, 175); "
        "border: 1px solid #7d6236; border-radius: 3px; padding: 1px 8px; font-weight: 700; }"
        "QPushButton:hover { background: rgba(235, 208, 150, 210); color: #241309; }"));
    pageButton_->setCursor(Qt::PointingHandCursor);
    pageButton_->setFocusPolicy(Qt::NoFocus);
    pageButton_->hide();
    connect(pageButton_,&QPushButton::clicked,this,[this] { setPage(page_==0?1:0); });
    setResults({});
}
bool QuickBattleResultWidget::loadAssets(const QString& root, QString* error) {
    if (error) error->clear();
    try {
        const auto assets=mnm::ui::loadMenuAssets(root,"Interface/QuickBattleEnd","screen (Quick Battle End).cfg");
        mnm::ui::MenuSpriteSheet loadedSprites;
        if (QFileInfo::exists(root + QLatin1Char('/') + QString::fromLatin1(kPortraitSpriteRel))) {
            loadedSprites = mnm::ui::loadMenuSprites(root, QString::fromLatin1(kPortraitSpriteRel));
            for (int p = 0; p < 12; ++p)
                (void)mnm::ui::spriteStates(loadedSprites, 27 + p * 3);
        }
        std::array<QRect,26> rectangles;
        std::array<int,26> alignments,fonts;
        std::array<QString,6> headings;
        std::array<QRect,4> portraits;
        std::array<QRect,3> buttons;
        std::array<QString,3> buttonLabels;
        for (int i=0;i<26;++i) {
            const auto entry=assets.layout.value(QString("TEXT_%1").arg(i+1));
            rectangles[i]=mnm::ui::rectangle(entry.value("Rect2"));
            alignments[i]=alignment(entry.value("Textflags")); fonts[i]=fontSize(entry.value("Font"));
            if (i<6) headings[i]=mnm::ui::textLabel(assets.strings,entry.value("Text"));
        }
        for (int i=0;i<4;++i) portraits[i]=mnm::ui::rectangle(assets.layout.value(QString("PICTUREBOX_%1").arg(i+1)).value("Rect2"));
        for (int i=0;i<3;++i) {
            const auto entry=assets.layout.value(QString("TEXTBUTTON_%1").arg(i+1));
            buttons[i]=mnm::ui::rectangle(entry.value("Rect2"));
            buttonLabels[i]=mnm::ui::textLabel(assets.strings,entry.value("Text"));
            if (entry.value("Font")!="LARGE") throw std::runtime_error("Invalid Quick Battle result button font");
        }
        mnm::ui::installMenuFonts(this,assets.fonts);
        background_=assets.background; portraitSprites_=std::move(loadedSprites);
        rectangles_=rectangles; alignments_=alignments; fontSizes_=fonts;
        portraitRectangles_=portraits; buttonRectangles_=buttons;
        for (int i=0;i<26;++i) labels_[i]->setAlignment(Qt::Alignment(alignments_[i]));
        for (int i=0;i<6;++i) labels_[i]->setText(headings[i]);
        // Native wrapping keeps the two-word handicap header within its CFG column.
        labels_[4]->setWordWrap(true);
        for (int i=0;i<3;++i) buttons_[i]->setText(buttonLabels[i]);
        setResults(results_); arrange(); update(); return true;
    } catch (const std::exception& failure) {
        if (error) *error=QString::fromUtf8(failure.what());
        return false;
    }
}
void QuickBattleResultWidget::updatePortraitVisuals() {
    const int base = page_ * kVisibleRowsPerPage;
    for (int i=0;i<4;++i) {
        const auto& player=results_.players[base + i];
        auto* label=portraits_[i];
        const bool hasSprite = player.active && player.portraitIndex >= 0 &&
                               player.portraitIndex <= 11 && !portraitSprites_.isEmpty();
        const QString border = portraitBorderColour(player.colourIndex);
        if (hasSprite) {
            const QImage& frame = portraitSprites_[27 + player.portraitIndex * 3].image;
            const QSize target = label->size().isValid() && !label->size().isEmpty()
                                     ? label->size().shrunkBy(QMargins(2, 2, 2, 2))
                                     : QSize(46, 46);
            const QSize clamped(qMax(1, target.width()), qMax(1, target.height()));
            label->setStyleSheet(QStringLiteral(
                "background: #1d150e; border: 2px solid %1; border-radius: 2px;").arg(border));
            label->setText(QString());
            label->setPixmap(QPixmap::fromImage(frame).scaled(
                clamped, Qt::KeepAspectRatio, Qt::SmoothTransformation));
            label->setToolTip(player.name);
            label->setVisible(true);
        } else {
            label->setStyleSheet(QStringLiteral(
                "color: #3e2313; background: transparent; border: 1px solid %1;").arg(border));
            label->setPixmap(QPixmap());
            label->setText(player.active ? player.portraitText : QString());
            label->setToolTip(player.active ? player.name : QString());
            label->setVisible(player.active && !player.portraitText.isEmpty());
        }
    }
}
void QuickBattleResultWidget::refreshVisibleRows() {
    int activeTotal = 0;
    bool hasPage2 = false;
    for (int s = 0; s < kMaxPlayers; ++s) {
        if (results_.players[s].active) {
            ++activeTotal;
            if (s >= kVisibleRowsPerPage)
                hasPage2 = true;
        }
    }
    if (!hasPage2)
        page_ = 0;
    const int base = page_ * kVisibleRowsPerPage;
    for (int i=0;i<4;++i) {
        const auto& player=results_.players[base + i];
        const std::array<QString,5> values{player.name,player.kills,player.deaths,player.handicapBonus,player.score};
        for (int column=0;column<5;++column) {
            auto* label=labels_[6+column*4+i]; label->setText(player.active?values[column]:QString()); label->setVisible(player.active);
        }
    }
    if (pageButton_) {
        pageButton_->setVisible(hasPage2);
        pageButton_->setText(
            page_ == 0
                ? QStringLiteral("Players 1-4 (%1)  ▸  5-8").arg(activeTotal)
                : QStringLiteral("Players 5-8 (%1)  ◂  1-4").arg(activeTotal));
    }
    updatePortraitVisuals();
}
void QuickBattleResultWidget::setPage(int page) {
    bool hasPage2 = false;
    for (int s = kVisibleRowsPerPage; s < kMaxPlayers; ++s) {
        if (results_.players[s].active) {
            hasPage2 = true;
            break;
        }
    }
    const int clamped = hasPage2 ? qBound(0, page, 1) : 0;
    if (page_ == clamped)
        return;
    page_ = clamped;
    refreshVisibleRows();
    arrange();
}
void QuickBattleResultWidget::setResults(const Results& results) {
    const bool actionsChanged=results.primaryAction!=results_.primaryAction || results.canQuit!=results_.canQuit;
    results_=results;
    refreshVisibleRows();
    const bool spectate=results.primaryAction==PrimaryAction::Spectate;
    const bool proceed=results.primaryAction==PrimaryAction::Continue;
    buttons_[0]->setVisible(spectate); buttons_[0]->setEnabled(spectate);
    buttons_[1]->setVisible(proceed); buttons_[1]->setEnabled(proceed);
    buttons_[2]->setEnabled(results.canQuit);
    const QString trimmedStats = results.matchStats.trimmed();
    matchStats_->setText(trimmedStats);
    matchStats_->setVisible(!trimmedStats.isEmpty());
    watchReplay_->setVisible(results.canWatchReplay);
    watchReplay_->setEnabled(results.canWatchReplay);
    arrange();
    auto* focused=focusWidget();
    if (isVisible() && (actionsChanged || !focused || !focused->isVisibleTo(this) || !focused->isEnabled())) focusFirstAction();
}
void QuickBattleResultWidget::focusFirstAction() {
    for (auto* button:buttons_) if (button->isEnabled()) { button->setFocus(Qt::OtherFocusReason); return; }
    setFocus(Qt::OtherFocusReason);
}
QRect QuickBattleResultWidget::contentRect() const { return mnm::ui::menuContentRect(size()); }
void QuickBattleResultWidget::arrange() {
    const auto canvas=contentRect(); const double scale=canvas.width()/800.0;
    auto map=[&](const QRect& r){return QRect(canvas.x()+qRound(r.x()*scale),canvas.y()+qRound(r.y()*scale),qRound(r.width()*scale),qRound(r.height()*scale));};
    for (int i=0;i<26;++i) {
        labels_[i]->setGeometry(map(rectangles_[i])); auto font=mnm::ui::menuFont(this,fontSizes_[i]==26?mnm::ui::MenuFontRole::Heading:mnm::ui::MenuFontRole::Body,scale); labels_[i]->setFont(font);
    }
    auto font=mnm::ui::menuFont(this,mnm::ui::MenuFontRole::Heading,scale);
    for (int i=0;i<3;++i) { buttons_[i]->setGeometry(map(buttonRectangles_[i])); buttons_[i]->setFont(font); }
    font=mnm::ui::menuFont(this,mnm::ui::MenuFontRole::Tooltip,scale);
    for (int i=0;i<4;++i) { portraits_[i]->setGeometry(map(portraitRectangles_[i])); portraits_[i]->setFont(font); }
    const QRect statsRect = results_.canWatchReplay ? QRect(36, 482, 532, 32) : QRect(36, 482, 728, 32);
    matchStats_->setGeometry(map(statsRect));
    auto statsFont = mnm::ui::menuFont(this, mnm::ui::MenuFontRole::Tooltip, scale);
    const int availStatsW = qMax(1, matchStats_->width() - qRound(16.0 * scale));
    const int minStatsPx = qMax(6, qRound(10.0 * scale));
    while (!matchStats_->text().isEmpty() && statsFont.pixelSize() > minStatsPx &&
           QFontMetrics(statsFont).horizontalAdvance(matchStats_->text()) > availStatsW) {
        statsFont.setPixelSize(statsFont.pixelSize() - 1);
    }
    matchStats_->setFont(statsFont);
    watchReplay_->setGeometry(map(QRect(578, 480, 186, 36)));
    watchReplay_->setFont(mnm::ui::menuFont(this, mnm::ui::MenuFontRole::Body, scale));
    if (pageButton_) {
        pageButton_->setGeometry(map(QRect(575, 100, 200, 24)));
        pageButton_->setFont(mnm::ui::menuFont(this, mnm::ui::MenuFontRole::Tooltip, scale));
    }
    updatePortraitVisuals();
}
void QuickBattleResultWidget::resizeEvent(QResizeEvent* event) { QWidget::resizeEvent(event); arrange(); }
void QuickBattleResultWidget::keyPressEvent(QKeyEvent* event) {
    if (event->key()==Qt::Key_Escape) {
        event->accept(); if (!event->isAutoRepeat() && results_.canQuit) emit actionRequested(Action::Quit); return;
    }
    if (event->key()==Qt::Key_Return || event->key()==Qt::Key_Enter) {
        event->accept();
        if (!event->isAutoRepeat()) for (auto* button:buttons_) if (button->hasFocus() && button->isEnabled()) { button->click(); break; }
        return;
    }
    QWidget::keyPressEvent(event);
}
void QuickBattleResultWidget::paintEvent(QPaintEvent*) {
    QPainter painter(this); painter.fillRect(rect(),Qt::black);
    if (background_.isNull()) painter.fillRect(contentRect(),QColor("#b39a6a"));
    else { painter.setRenderHint(QPainter::SmoothPixmapTransform); painter.drawImage(contentRect(),background_); }
}
