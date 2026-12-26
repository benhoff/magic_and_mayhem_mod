#include "native_confirm_modal.hpp"
#include "../../assets/asset_file.hpp"
#include "../../assets/ui_config_catalog.hpp"
#include "menu_assets.hpp"
#include "menu_fonts.hpp"
#include <QEvent>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QLinearGradient>
#include <QPainter>
#include <QPushButton>
#include <algorithm>
#include <filesystem>
#include <stdexcept>

NativeConfirmModal::NativeConfirmModal(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("nativeConfirmModal"));
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_StyledBackground, false);
    if (parent) parent->installEventFilter(this);

    button0_ = new QPushButton(QStringLiteral("Yes"), this);
    button0_->setObjectName(QStringLiteral("nativeModalButton0"));
    button0_->setCursor(Qt::PointingHandCursor);
    button0_->setStyleSheet(mnm::ui::menuButtonStyle());
    connect(button0_, &QPushButton::clicked, this, [this] { submitAnswer(0u); });

    button1_ = new QPushButton(QStringLiteral("No"), this);
    button1_->setObjectName(QStringLiteral("nativeModalButton1"));
    button1_->setCursor(Qt::PointingHandCursor);
    button1_->setStyleSheet(mnm::ui::menuButtonStyle());
    connect(button1_, &QPushButton::clicked, this, [this] { submitAnswer(1u); });

    hide();
}

bool NativeConfirmModal::loadAssets(const QString& installationRoot, QString* error) {
    if (error) error->clear();
    background_ = QImage{};
    defaultYes_ = QStringLiteral("Yes");
    defaultNo_ = QStringLiteral("No");
    defaultOk_ = QStringLiteral("OK");
    defaultCancel_ = QStringLiteral("Cancel");
    defaultPrompt_ = QStringLiteral("Are you sure?");
    try {
        if (auto storeRes = mnm::assets::AssetStore::create(
                std::filesystem::path(installationRoot.toStdString()));
            std::holds_alternative<mnm::assets::AssetStore>(storeRes)) {
            const auto& store = std::get<mnm::assets::AssetStore>(storeRes);
            if (auto dlg = mnm::assets::loadCfgStringTable(store, "CFG/common dialog text.cfg");
                std::holds_alternative<mnm::assets::CfgStringTable>(dlg)) {
                const auto& tbl = std::get<mnm::assets::CfgStringTable>(dlg);
                auto assign = [&tbl](std::uint32_t id, QString& dst) {
                    if (const auto* s = tbl.find(id); s && !s->empty())
                        dst = QString::fromStdString(*s);
                };
                assign(0u, defaultYes_);
                assign(1u, defaultNo_);
                assign(2u, defaultOk_);
                assign(3u, defaultCancel_);
                assign(7u, defaultPrompt_);
            }
        }
        if (button0_) button0_->setText(defaultYes_);
        if (button1_) button1_->setText(defaultNo_);
        mnm::ui::installMenuFonts(this, mnm::ui::loadMenuFonts(installationRoot));
        background_ = mnm::ui::loadMenuImage(installationRoot, QStringLiteral("Bitmaps/dlgback 800x600.bmp"), QSize(416, 280));
        arrange();
        update();
        return !background_.isNull();
    } catch (const std::exception& e) {
        if (error) *error = QString::fromUtf8(e.what());
        return false;
    }
}

void NativeConfirmModal::clearModal() {
    if (!active_ && !isVisible()) return;
    active_ = false;
    current_ = {};
    answeredSequence_ = 0u;
    hide();
}

void NativeConfirmModal::applyModal(const HudConfirmModalSnapshot& modal) {
    if (!modal.active || modal.sequence == 0u || modal.buttonCount < 1u || modal.buttonCount > 2u) {
        clearModal();
        return;
    }
    const bool newModal = !active_ || current_.sequence != modal.sequence;
    if (newModal) answeredSequence_ = 0u;

    current_ = modal;
    active_ = true;

    if (parentWidget() && geometry() != parentWidget()->rect()) {
        setGeometry(parentWidget()->rect());
    }
    const bool waiting = (answeredSequence_ == current_.sequence);
    const bool twoButtons = current_.buttonCount >= 2u;
    button0_->setText(current_.button0.isEmpty() ? (twoButtons ? defaultYes_ : defaultOk_) : current_.button0);
    button0_->setVisible(true);
    button0_->setEnabled(!waiting);

    const QString resolvedBtn1 = current_.button1.isEmpty() ? defaultNo_ : current_.button1;
    button1_->setText(twoButtons ? resolvedBtn1 : QString{});
    button1_->setVisible(twoButtons);
    button1_->setEnabled(!waiting && twoButtons);

    arrange();
    if (!isVisible()) {
        show();
        raise();
        if (twoButtons) button1_->setFocus(Qt::OtherFocusReason);
        else button0_->setFocus(Qt::OtherFocusReason);
    } else {
        raise();
    }
    update();
}

void NativeConfirmModal::submitAnswer(std::uint32_t answer) {
    if (!active_ || answeredSequence_ == current_.sequence) return;
    if (answer >= current_.buttonCount) return;
    answeredSequence_ = current_.sequence;
    button0_->setEnabled(false);
    button1_->setEnabled(false);
    Q_EMIT answerRequested(answer, current_.sequence);
}

QRect NativeConfirmModal::panelRect() const {
    const int maxW = std::max(280, width() - 64);
    const int maxH = std::max(180, height() - 64);
    int pw = background_.isNull() ? 520 : background_.width();
    int ph = background_.isNull() ? 320 : background_.height();
    const double scale = std::min({1.15, double(maxW) / double(pw), double(maxH) / double(ph)});
    pw = std::max(260, qRound(pw * scale));
    ph = std::max(170, qRound(ph * scale));
    return QRect((width() - pw) / 2, (height() - ph) / 2, pw, ph);
}

void NativeConfirmModal::arrange() {
    const QRect pr = panelRect();
    const double scale = std::clamp(double(pr.width()) / 580.0, 0.65, 1.2);
    const bool twoButtons = !button1_->isHidden();
    const int minBtnW = qRound(132.0 * scale);
    const int maxBtnW = twoButtons ? std::max(minBtnW, qRound(pr.width() * 0.39))
                                   : std::max(minBtnW, qRound(pr.width() * 0.72));
    const int btnH = qRound(38.0 * scale);
    const int btnY = pr.bottom() - qRound(pr.height() * 0.22) - btnH / 2;

    QFont btnFont = mnm::ui::menuFont(this, mnm::ui::MenuFontRole::Heading, 0.85 * scale);
    auto widestTextPx = [&](const QFont& f) {
        const QFontMetrics fm(f);
        int w = fm.horizontalAdvance(button0_->text());
        if (twoButtons)
            w = std::max(w, fm.horizontalAdvance(button1_->text()));
        return w;
    };
    const int horizPad = std::max(16, qRound(20.0 * scale));
    while (btnFont.pixelSize() > 11 && widestTextPx(btnFont) + horizPad > maxBtnW) {
        btnFont.setPixelSize(btnFont.pixelSize() - 1);
    }
    const int btnW = std::clamp(widestTextPx(btnFont) + horizPad, minBtnW, maxBtnW);
    button0_->setFont(btnFont);
    button1_->setFont(btnFont);

    if (twoButtons) {
        const int leftCenter = pr.left() + qRound(pr.width() * 0.29);
        const int rightCenter = pr.left() + qRound(pr.width() * 0.71);
        button0_->setGeometry(leftCenter - btnW / 2, btnY, btnW, btnH);
        button1_->setGeometry(rightCenter - btnW / 2, btnY, btnW, btnH);
    } else {
        button0_->setGeometry(pr.center().x() - btnW / 2, btnY, btnW, btnH);
    }
}

void NativeConfirmModal::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    arrange();
}

void NativeConfirmModal::keyPressEvent(QKeyEvent* event) {
    if (!active_) {
        QWidget::keyPressEvent(event);
        return;
    }
    if (event->key() == Qt::Key_Escape && !event->isAutoRepeat()) {
        event->accept();
        submitAnswer(current_.buttonCount >= 2u ? 1u : 0u);
        return;
    }
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) && !event->isAutoRepeat()) {
        event->accept();
        if (button0_->hasFocus()) submitAnswer(0u);
        else if (!button1_->isHidden() && button1_->hasFocus()) submitAnswer(1u);
        else submitAnswer(current_.buttonCount >= 2u ? 1u : 0u);
        return;
    }
    QWidget::keyPressEvent(event);
}

bool NativeConfirmModal::eventFilter(QObject* watched, QEvent* event) {
    if (watched == parentWidget() && event->type() == QEvent::Resize) {
        setGeometry(parentWidget()->rect());
        arrange();
    }
    return QWidget::eventFilter(watched, event);
}

void NativeConfirmModal::paintEvent(QPaintEvent*) {
    if (!active_) return;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);

    // Subtle dim backdrop over the native UI.
    p.fillRect(rect(), QColor(8, 12, 20, 155));

    const QRect pr = panelRect();
    if (!background_.isNull()) {
        p.drawImage(pr, background_);
    } else {
        QLinearGradient fill(pr.topLeft(), pr.bottomLeft());
        fill.setColorAt(0.0, QColor("#e8d6b0"));
        fill.setColorAt(1.0, QColor("#cbb07e"));
        p.setBrush(fill);
        p.setPen(QPen(QColor("#8e6936"), 2.5));
        p.drawRoundedRect(pr, 8, 8);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor("#bd9954"), 1.2));
        p.drawRoundedRect(pr.adjusted(10, 10, -10, -10), 4, 4);
    }

    const double scale = std::clamp(double(pr.width()) / 580.0, 0.65, 1.2);
    const QRect textRect(pr.left() + qRound(pr.width() * 0.14),
                         pr.top() + qRound(pr.height() * 0.22),
                         qRound(pr.width() * 0.72),
                         qRound(pr.height() * 0.42));
    p.setFont(mnm::ui::menuFont(this, mnm::ui::MenuFontRole::Heading, 0.95 * scale));
    p.setPen(QColor("#241406"));
    p.drawText(textRect, Qt::AlignCenter | Qt::TextWordWrap,
               current_.prompt.isEmpty() ? defaultPrompt_ : current_.prompt);
}
