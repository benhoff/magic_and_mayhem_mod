#include "battle_result_widget.hpp"
#include "menu_assets.hpp"
#include <QFontMetrics>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <algorithm>
#include <stdexcept>
#include <vector>

namespace {
int alignment(const QString& value) {
    if (value == "LEFT") return Qt::AlignLeft | Qt::AlignVCenter;
    if (value == "RIGHT") return Qt::AlignRight | Qt::AlignVCenter;
    if (value == "CENTRE" || value == "MIDDLE") return Qt::AlignHCenter | Qt::AlignVCenter;
    throw std::runtime_error("Invalid result text alignment");
}
int fontSize(const QString& value) {
    if (value == "LARGE") return 26;
    if (value == "SMALL") return 20;
    throw std::runtime_error("Invalid result font role");
}
void fitLabelFont(QLabel* label, QFont font, double scale, bool wrapped, int horizontalMarginPx = 0) {
    const QString text = label->text();
    if (text.isEmpty() || label->width() <= 0 || label->height() <= 0) {
        label->setFont(font);
        return;
    }
    const int availW = qMax(1, label->width() - horizontalMarginPx);
    const int availH = qMax(1, label->height());
    const int minPx = qMax(6, qRound(10.0 * scale));
    if (wrapped) {
        const int flags = int(label->alignment()) | Qt::TextWordWrap;
        while (font.pixelSize() > minPx) {
            const QFontMetrics fm(font);
            const QRect bounds = fm.boundingRect(QRect(0, 0, availW, 10000), flags, text);
            if (bounds.width() <= availW && bounds.height() <= availH) break;
            font.setPixelSize(font.pixelSize() - 1);
        }
    } else {
        while (font.pixelSize() > minPx && QFontMetrics(font).horizontalAdvance(text) > availW) {
            font.setPixelSize(font.pixelSize() - 1);
        }
    }
    label->setFont(font);
}
}
BattleResultWidget::BattleResultWidget(QWidget* parent) : QWidget(parent) {
    resize(800,600); setMinimumSize(320,240);
    for (int i=0;i<21;++i) {
        labels_[i]=new QLabel(this);
        labels_[i]->setObjectName(QString("battleResultText%1").arg(i+1));
        labels_[i]->setTextFormat(Qt::PlainText);
        labels_[i]->setStyleSheet("color: #3e2313; background: transparent;");
        if (i==19) labels_[i]->setWordWrap(true);
        fontSizes_[i]=26; alignments_[i]=Qt::AlignLeft | Qt::AlignVCenter;
    }
    title_=new QLabel(this); title_->setObjectName("battleResultTitle");
    title_->setTextFormat(Qt::PlainText); title_->setAlignment(Qt::AlignCenter);
    title_->setStyleSheet("color: #3e2313; background: transparent;");
    matchStats_=new QLabel(this); matchStats_->setObjectName("battleResultMatchStats");
    matchStats_->setTextFormat(Qt::PlainText); matchStats_->setAlignment(Qt::AlignCenter);
    matchStats_->setStyleSheet(
        "color: #3a2112; background: rgba(242, 226, 186, 150); "
        "border: 1px solid rgba(122, 86, 44, 150); border-radius: 4px; padding: 1px 8px;");
    matchStats_->hide();
    continue_=new QPushButton("OK",this);
    continue_->setObjectName("battleResultContinue");
    continue_->setStyleSheet(mnm::ui::menuButtonStyle());
    continue_->setCursor(Qt::PointingHandCursor);
    connect(continue_,&QPushButton::clicked,this,&BattleResultWidget::continueRequested);
    watchReplay_=new QPushButton(QStringLiteral("Watch Replay"),this);
    watchReplay_->setObjectName(QStringLiteral("battleResultWatchReplay"));
    watchReplay_->setStyleSheet(QStringLiteral(
        "QPushButton { color: #f6e7c1; background: rgba(48, 34, 20, 220); "
        "border: 1px solid #c4a466; border-radius: 4px; padding: 3px 12px; font-weight: 700; }"
        "QPushButton:hover { background: rgba(76, 54, 30, 235); border-color: #ffe086; }"
        "QPushButton:pressed { background: rgba(34, 24, 14, 240); }"));
    watchReplay_->setCursor(Qt::PointingHandCursor);
    watchReplay_->setToolTip(QStringLiteral("Open the recorded MNMREP01 replay in Replay Viewer"));
    watchReplay_->hide();
    connect(watchReplay_,&QPushButton::clicked,this,&BattleResultWidget::watchReplayRequested);
    setResults({});
}
bool BattleResultWidget::loadAssets(const QString& root, Outcome outcome, QString* error) {
    if (error) error->clear();
    try {
        const QString name=outcome==Outcome::Victory?"Victory":"Defeat";
        const auto assets=mnm::ui::loadMenuAssets(root,"Interface/BattleEnd",
            "screen (Battle End - "+name+").cfg","JPG",QSize(800,600),"Battle "+name+" Screen");
        std::array<QRect,21> rectangles;
        std::array<int,21> alignments,fonts;
        std::array<QString,21> texts;
        for (int i=0;i<21;++i) {
            const auto entry=assets.layout.value(QString("TEXT_%1").arg(i+1));
            rectangles[i]=mnm::ui::rectangle(entry.value("Rect2"));
            alignments[i]=alignment(entry.value("TextFlags")); fonts[i]=fontSize(entry.value("Font"));
            // Only these three sections contain fixed string-table labels.
            if (i==0 || i==1 || i==16 || i==20) texts[i]=mnm::ui::textLabel(assets.strings,entry.value("Text"));
        }
        const auto button=assets.layout.value("TEXTBUTTON_1");
        const auto buttonRect=mnm::ui::rectangle(button.value("Rect2"));
        const auto buttonLabel=mnm::ui::textLabel(assets.strings,button.value("Text"));
        if (button.value("Font")!="LARGE") throw std::runtime_error("Invalid result button font");
        mnm::ui::installMenuFonts(this,assets.fonts);
        background_=assets.background; outcome_=outcome; rectangles_=rectangles;
        alignments_=alignments; fontSizes_=fonts; continueRect_=buttonRect;
        for (int i=0;i<21;++i) { labels_[i]->setText(texts[i]); labels_[i]->setAlignment(Qt::Alignment(alignments_[i])); }
        ratingLabel_=texts[20]; continue_->setText(buttonLabel);
        setWindowTitle("Magic & Mayhem — "+name.toLower()+" results preview");
        setResults(results_); arrange(); update(); return true;
    } catch (const std::exception& failure) {
        if (error) *error=QString::fromUtf8(failure.what());
        return false;
    }
}
void BattleResultWidget::setResults(const Results& results) {
    results_=results;
    title_->setText(results.title); title_->setVisible(!results.title.isEmpty());
    bool anyReward=false;
    for (int i=0;i<7;++i) {
        const bool active=!results.rewards[i].achievement.isEmpty() || !results.rewards[i].points.isEmpty();
        anyReward=anyReward || active;
        labels_[2+i*2]->setText(results.rewards[i].achievement);
        labels_[3+i*2]->setText(results.rewards[i].points);
        labels_[2+i*2]->setVisible(active); labels_[3+i*2]->setVisible(active);
    }
    labels_[0]->setVisible(anyReward); labels_[1]->setVisible(anyReward);
    // Rating and totals occupy overlapping rectangles in the installed layouts.
    const QString trimmedRating=results.rating.trimmed();
    const bool totals=trimmedRating.isEmpty() && !results.totalPoints.isEmpty();
    labels_[16]->setVisible(totals); labels_[17]->setVisible(totals);
    labels_[17]->setText(results.totalPoints);
    labels_[18]->setText("/  "+results.maximumPoints);
    labels_[18]->setVisible(totals && !results.maximumPoints.isEmpty());
    labels_[19]->setText(results.summary); labels_[19]->setVisible(!results.summary.isEmpty());
    const QString ratingText=
        (!ratingLabel_.isEmpty() && trimmedRating.startsWith(ratingLabel_,Qt::CaseInsensitive))
            ? trimmedRating
            : (ratingLabel_.isEmpty() ? trimmedRating : (ratingLabel_+QLatin1Char(' ')+trimmedRating));
    labels_[20]->setText(ratingText); labels_[20]->setVisible(!trimmedRating.isEmpty());
    const QString trimmedStats=results.matchStats.trimmed();
    matchStats_->setText(trimmedStats);
    matchStats_->setVisible(!trimmedStats.isEmpty());
    watchReplay_->setVisible(results.canWatchReplay);
    watchReplay_->setEnabled(results.canWatchReplay);
    arrange();
}
void BattleResultWidget::setOriginalReport(const QString& title,const std::array<QString,21>& texts) {
    title_->setText(title);title_->setVisible(!title.isEmpty());
    matchStats_->clear(); matchStats_->hide();
    watchReplay_->hide(); watchReplay_->setEnabled(false);
    for(int i=0;i<21;++i){labels_[i]->setText(texts[i]);labels_[i]->setVisible(!texts[i].isEmpty());}
    arrange();
}
QRect BattleResultWidget::contentRect() const { return mnm::ui::menuContentRect(size()); }
void BattleResultWidget::focusContinue() { continue_->setFocus(Qt::OtherFocusReason); }
void BattleResultWidget::arrange() {
    const auto canvas=contentRect(); const double scale=canvas.width()/800.0;
    auto map=[&](const QRect& r) { return QRect(canvas.x()+qRound(r.x()*scale),canvas.y()+qRound(r.y()*scale),qRound(r.width()*scale),qRound(r.height()*scale)); };
    std::array<QRect,21> layoutRects=rectangles_;

    // Keep Victory summary inside the inner parchment frame (x=18..782, y=100..486)
    // and maximum-points readout inside the bottom-right ornate pill box (right<=776).
    if (outcome_==Outcome::Victory) {
        if (layoutRects[19].isValid() && (layoutRects[19].left()<36 || layoutRects[19].right()>764)) {
            const int left=qMax(layoutRects[19].left(),36);
            const int right=qMin(layoutRects[19].right(),764);
            if (right>left) {
                const bool inFooterBand=layoutRects[19].top()>=425 && layoutRects[19].bottom()<=485;
                const int top=inFooterBand ? qMin(layoutRects[19].top(),430) : layoutRects[19].top();
                const int bottom=inFooterBand ? 478 : layoutRects[19].bottom();
                layoutRects[19]=QRect(QPoint(left,top),QPoint(right,bottom));
            }
        }
        if (layoutRects[18].isValid() && layoutRects[18].left()>=650 && layoutRects[18].right()>776) {
            layoutRects[18].setRight(776);
        }
    }

    // Compact active reward rows inside the available vertical band when 6-7 rows would
    // otherwise overlap the summary line, cross the Victory parchment frame border, or collide
    // with the totals/rating footer.
    std::vector<int> activeRows;
    activeRows.reserve(7);
    for (int row=0;row<7;++row) {
        if (!labels_[2+row*2]->isHidden() || !labels_[3+row*2]->isHidden()) activeRows.push_back(row);
    }
    if (!activeRows.empty() && layoutRects[2].isValid()) {
        const bool hasHeader=(!labels_[0]->isHidden() && layoutRects[0].isValid()) ||
                             (!labels_[1]->isHidden() && layoutRects[1].isValid());
        const int headerBottom=hasHeader
            ? qMax(labels_[0]->isHidden()?0:layoutRects[0].bottom(),
                   labels_[1]->isHidden()?0:layoutRects[1].bottom())
            : 0;
        const int firstRowTop=layoutRects[2+activeRows.front()*2].top();
        int rowsBottom=continueRect_.isValid() ? (continueRect_.top()-8) : 540;
        if (outcome_==Outcome::Victory && headerBottom>0 && headerBottom<180 && rowsBottom>478) {
            rowsBottom=478;
        }
        if (!labels_[19]->isHidden() && layoutRects[19].isValid() && layoutRects[19].top()>firstRowTop) {
            rowsBottom=qMin(rowsBottom,layoutRects[19].top()-6);
        }
        for (int footerIdx:{16,17,18,20}) {
            if (!labels_[footerIdx]->isHidden() && layoutRects[footerIdx].isValid() &&
                layoutRects[footerIdx].top()>firstRowTop) {
                rowsBottom=qMin(rowsBottom,layoutRects[footerIdx].top()-6);
            }
        }
        bool needsCompact=false;
        for (int row:activeRows) {
            const int bottom=qMax(layoutRects[2+row*2].bottom(),layoutRects[3+row*2].bottom());
            if (bottom>rowsBottom) { needsCompact=true; break; }
        }
        if (needsCompact) {
            const int bandTop=(hasHeader && headerBottom>0 && headerBottom<firstRowTop)
                ? (headerBottom+6) : firstRowTop;
            const int count=int(activeRows.size());
            if (rowsBottom>bandTop && count>0) {
                const int avail=rowsBottom-bandTop;
                const int pitch=avail/count;
                const int rowH=qMin(35,qMax(18,pitch-2));
                for (int k=0;k<count;++k) {
                    const int row=activeRows[std::size_t(k)];
                    const int y=bandTop+k*pitch;
                    layoutRects[2+row*2]=QRect(layoutRects[2+row*2].x(),y,layoutRects[2+row*2].width(),rowH);
                    layoutRects[3+row*2]=QRect(layoutRects[3+row*2].x(),y,layoutRects[3+row*2].width(),rowH);
                }
            }
        }
    }

    for (int i=0;i<21;++i) {
        labels_[i]->setGeometry(map(layoutRects[i]));
        auto font=mnm::ui::menuFont(this,fontSizes_[i]==26?mnm::ui::MenuFontRole::Heading:mnm::ui::MenuFontRole::Body,scale);
        const bool isRewardText=(i>=2 && i<16 && (i%2)==0);
        const int marginPx=isRewardText ? qRound(8.0*scale) : 0;
        fitLabelFont(labels_[i],font,scale,i==19,marginPx);
    }
    // Native banner placement: the CFG provides no title rectangle; keep inside ornate end-caps.
    title_->setGeometry(map(QRect(110,25,580,55)));
    auto titleFont=mnm::ui::menuFont(this,mnm::ui::MenuFontRole::Heading,scale);
    fitLabelFont(title_,titleFont,scale,false);
    matchStats_->setGeometry(map(QRect(48,84,704,28)));
    auto statsFont=mnm::ui::menuFont(this,mnm::ui::MenuFontRole::Tooltip,scale);
    fitLabelFont(matchStats_,statsFont,scale,false,qRound(16.0*scale));
    continue_->setGeometry(map(continueRect_));
    auto font=mnm::ui::menuFont(this,mnm::ui::MenuFontRole::Heading,scale); continue_->setFont(font);
    const QRect replayRect=(continueRect_.isValid() && continueRect_.right()<=500)
        ? QRect(515,548,235,38)
        : QRect(48,548,235,38);
    watchReplay_->setGeometry(map(replayRect));
    auto replayFont=mnm::ui::menuFont(this,mnm::ui::MenuFontRole::Body,scale);
    watchReplay_->setFont(replayFont);
}
void BattleResultWidget::resizeEvent(QResizeEvent* event) { QWidget::resizeEvent(event); arrange(); }
void BattleResultWidget::keyPressEvent(QKeyEvent* event) {
    if (event->key()==Qt::Key_Return || event->key()==Qt::Key_Enter || event->key()==Qt::Key_Escape) {
        event->accept(); if (!event->isAutoRepeat()) emit continueRequested(); return;
    }
    QWidget::keyPressEvent(event);
}
void BattleResultWidget::paintEvent(QPaintEvent*) {
    QPainter painter(this); painter.fillRect(rect(),Qt::black);
    if (background_.isNull()) painter.fillRect(contentRect(),QColor("#b39a6a"));
    else { painter.setRenderHint(QPainter::SmoothPixmapTransform); painter.drawImage(contentRect(),background_); }
}
