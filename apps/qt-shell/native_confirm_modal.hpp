#pragma once
#include "native_overlay_types.hpp"
#include <QImage>
#include <QWidget>
#include <cstdint>

class QPushButton;

// Pure Qt overlay confirmation dialog for Chaos.exe ConfirmDialog modals
// (Quit Game, Quit Battle, Save Overwrite, Load/Delete). Consumes read-only
// HudConfirmModalSnapshot values and emits semantic button answers (0 or 1).
class NativeConfirmModal final : public QWidget {
    Q_OBJECT
public:
    explicit NativeConfirmModal(QWidget* parent = nullptr);
    bool loadAssets(const QString& installationRoot, QString* error = nullptr);
    void applyModal(const HudConfirmModalSnapshot& modal);
    void clearModal();
    bool modalActive() const { return active_; }
    std::uint32_t modalSequence() const { return active_ ? current_.sequence : 0u; }
    QString defaultYesLabel() const { return defaultYes_; }
    QString defaultNoLabel() const { return defaultNo_; }
    QString defaultOkLabel() const { return defaultOk_; }
    QString defaultCancelLabel() const { return defaultCancel_; }
    QString defaultConfirmPrompt() const { return defaultPrompt_; }

Q_SIGNALS:
    void answerRequested(std::uint32_t answer, std::uint32_t sequence);

protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    bool eventFilter(QObject*, QEvent*) override;

private:
    QRect panelRect() const;
    void arrange();
    void submitAnswer(std::uint32_t answer);

    QImage background_;
    HudConfirmModalSnapshot current_;
    bool active_ = false;
    std::uint32_t answeredSequence_ = 0;
    QPushButton* button0_ = nullptr;
    QPushButton* button1_ = nullptr;
    QString defaultYes_ = QStringLiteral("Yes");
    QString defaultNo_ = QStringLiteral("No");
    QString defaultOk_ = QStringLiteral("OK");
    QString defaultCancel_ = QStringLiteral("Cancel");
    QString defaultPrompt_ = QStringLiteral("Are you sure?");
};
